#pragma once

// =============================================================================
// CrosspointReaderScreen -- EPUB reader over the vendored CrossPoint engine
// (lib/crosspoint), replacing TextReaderScreen on GDEQ031T10 boards behind
// MECK_CROSSPOINT_READER. Real EPUB rendering at native 240x320: CSS subset,
// embedded images, hyphenation, kerning/ligatures, chapter structure.
//
// Deferred-push display model: the engine lays out and draws pages into the
// MeckHal HalDisplay's private 1-bpp framebuffer; render() blits that buffer
// into Meck's GxEPD2 frame at raw (native) resolution, so UITask keeps owning
// the panel refresh and mesh toasts still composite over book pages.
//
// Chapter pagination is incremental: poll() lays out a couple of pages per
// loop tick, so the mesh loop keeps running while a chapter builds.
//
// A book list appears when /books holds more than one .epub. Position, font
// size, and orientation persist across reboots (/books/.crosspoint/resume.bin).
//
// Keys: right/'n'/space = next page, left/'p' = previous page,
//       shift+'n' / shift+'p' = next / previous chapter (spine item),
//       'f' = cycle font size, 'r' = toggle sideways reading,
//       'c' = rebuild this book's cache,
//       'q' / Esc = book list (multiple books) or exit to home.
// Touch: tap trailing two-thirds = next page, leading third = previous;
//        swipes follow the reading direction.
// =============================================================================

#ifdef MECK_CROSSPOINT_READER

#include <Epub.h>
#include <Epub/Page.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/Section.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
// NOTE: never include the vendored <Logging.h> here -- it #defines Serial to a
// deprecation shim, which must not leak into Meck application code.
#include "CrosspointBookmarks.h"
#include <SD.h>
#include <Epub/blocks/ImageBlock.h>
#include <builtinFonts/notoserif_6_regular.h>
#include <builtinFonts/notoserif_6_bold.h>
#include <builtinFonts/notoserif_6_italic.h>
#include <builtinFonts/notoserif_6_bolditalic.h>
#include <builtinFonts/notoserif_7_regular.h>
#include <builtinFonts/notoserif_7_bold.h>
#include <builtinFonts/notoserif_7_italic.h>
#include <builtinFonts/notoserif_7_bolditalic.h>
#include <builtinFonts/notoserif_8_regular.h>
#include <builtinFonts/notoserif_8_bold.h>
#include <builtinFonts/notoserif_8_italic.h>
#include <builtinFonts/notoserif_8_bolditalic.h>
#include <builtinFonts/notoserif_9_regular.h>
#include <builtinFonts/notoserif_9_bold.h>
#include <builtinFonts/notoserif_9_italic.h>
#include <builtinFonts/notoserif_9_bolditalic.h>
#include <builtinFonts/notoserif_10_regular.h>
#include <builtinFonts/notoserif_10_bold.h>
#include <builtinFonts/notoserif_10_italic.h>
#include <builtinFonts/notoserif_10_bolditalic.h>
#include <builtinFonts/notoserif_12_regular.h>
#include <builtinFonts/notoserif_12_bold.h>
#include <builtinFonts/notoserif_12_italic.h>
#include <builtinFonts/notoserif_12_bolditalic.h>
#include <helpers/ui/UIScreen.h>
#include <helpers/ui/GxEPDDisplay.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#define CROSSPOINT_MARGIN 8

static constexpr int CROSSPOINT_FONT_SIZES[] = {6, 7, 8, 9, 10, 12};  // 'f' cycle order; default 6pt
static constexpr int CROSSPOINT_FONT_SIZE_COUNT = 6;

class CrosspointReaderScreen : public UIScreen {
  std::function<void()> _exitCb;
  std::function<void()> _legacyTxtCb;  // jump to the classic TXT pager
  GfxRenderer* _renderer = nullptr;
  std::shared_ptr<Epub> _epub;
  std::unique_ptr<Section> _section;
  ReaderRenderSpec _spec;
  int _spine = 0;
  int _fontIdx = 0;
  // 0 = portrait, 1 = landscape (logical-right at the panel's physical top),
  // 2 = landscape flipped 180 degrees. 'r' cycles through all three.
  uint8_t _orient = 0;
  // Typography settings (upstream CrossPointSettings value spaces).
  uint8_t _lineSpacing = 1;   // 0 Tight, 1 Normal, 2 Wide, 3 Extra Wide
  uint8_t _alignment = 0;     // 0 Justified, 1 Left, 2 Center, 3 Right, 4 Book Style
  bool _extraParaSpacing = false;
  bool _hyphenation = true;
  bool _nightMode = false;    // reader-local invert (XORs with Meck dark mode)
  bool _ready = false;
  bool _wantsLegacyTxt = false;
  char _status[96] = "not initialized";

  // Book picker: shown when /books holds more than one .epub (or after 'q'
  // from a book with others available).
  enum class Mode { PICKING, READING, NAV, HELP };
  Mode _mode = Mode::PICKING;
  Mode _helpReturn = Mode::READING;  // where '?' came from

  // Shared list UI for "links on this page" and the table of contents.
  struct NavItem {
    String label;
    String href;    // set for page links (may carry a #fragment)
    int spineIdx;   // set (>=0) for TOC entries
    String anchor;  // TOC fragment
  };
  std::vector<NavItem> _navItems;
  int _navCursor = 0;
  const char* _navTitle = "";
  // What the NAV list currently shows, so Enter dispatches correctly.
  enum class NavKind { LINKS, TOC, MENU, FONT, ORIENT, BOOKMARKS, PERCENT, EOB, TEXTMENU, SPACING, ALIGN };
  NavKind _navKind = NavKind::LINKS;
  // Reader-menu actions (upstream EpubReaderMenuActivity's entry set, reduced
  // to what this port implements).
  enum MenuAction {
    MA_CHAPTERS,
    MA_FOOTNOTES,
    MA_BOOKMARKS,
    MA_TOGGLE_BOOKMARK,
    MA_TEXT,
    MA_NIGHT,
    MA_ORIENT,
    MA_PERCENT,
    MA_LIST,
    MA_CACHE,
    MA_HOME,
    // Text Settings submenu rows
    MA_TS_SIZE,
    MA_TS_SPACING,
    MA_TS_PARA,
    MA_TS_ALIGN,
    MA_TS_HYPH
  };
  std::vector<int> _navActions;

  // Bookmarks (upstream-compatible JSON sidecars; see CrosspointBookmarks.h).
  std::vector<BookmarkEntry> _bookmarks;
  bool _curPageBookmarked = false;
  // Bookmark jump in flight: a visible-text offset resolved once layout knows it.
  int64_t _pendingOffset = -1;

  // Does `b` name the reader's current page? Exact when both sides carry a
  // visible-text offset; page-number fallback otherwise.
  bool bookmarkMatchesCurrent(const BookmarkEntry& b) const {
    if (!_section || b.computedSpineIndex != _spine) return false;
    if (b.hasVisibleTextOffset) {
      const auto off = _section->getVisibleTextOffsetForPage((uint16_t)_section->currentPage);
      return off.has_value() && *off == b.visibleTextOffset;
    }
    return b.computedChapterProgress == _section->currentPage;
  }

  void updateBookmarkFlag() {
    _curPageBookmarked = false;
    if (_bookmarks.empty() || !_section) return;
    for (const auto& b : _bookmarks) {
      if (bookmarkMatchesCurrent(b)) {
        _curPageBookmarked = true;
        return;
      }
    }
  }

  // Mirrors upstream EpubReaderActivity::toggleBookmark, minus the sync xpath.
  void toggleBookmark() {
    if (!_epub || !_section) return;
    const size_t before = _bookmarks.size();
    _bookmarks.erase(
        std::remove_if(_bookmarks.begin(), _bookmarks.end(), [&](const BookmarkEntry& b) { return bookmarkMatchesCurrent(b); }),
        _bookmarks.end());
    if (_bookmarks.size() == before) {
      BookmarkEntry entry;
      const int pageCount = _section->estimatedTotalPages();
      const float frac = pageCount > 0 ? (float)_section->currentPage / (float)pageCount : 0.0f;
      entry.percentage = _epub->calculateProgress(_spine, frac);  // 0.0-1.0
      entry.summary = BookmarkUtil::sanitizeBookmarkSummary(_section->getTextFromSectionFile());
      entry.computedSpineIndex = (uint16_t)_spine;
      entry.computedChapterPageCount = (uint16_t)pageCount;
      entry.computedChapterProgress = (uint16_t)_section->currentPage;
      const auto off = _section->getVisibleTextOffsetForPage((uint16_t)_section->currentPage);
      if (off.has_value()) {
        entry.visibleTextOffset = *off;
        entry.hasVisibleTextOffset = true;
      }
      _bookmarks.insert(_bookmarks.begin(), entry);
      _curPageBookmarked = true;
    } else {
      _curPageBookmarked = false;
    }
    BookmarkFile::save(std::string(_epub->getPath()), _bookmarks);
  }

  void openBookmarksList() {
    if (_bookmarks.empty()) return;
    _navItems.clear();
    _navActions.clear();
    for (size_t i = 0; i < _bookmarks.size(); i++) {
      char label[96];
      snprintf(label, sizeof(label), "%d%%  %s", (int)(_bookmarks[i].percentage * 100.0f + 0.5f),
               _bookmarks[i].summary.c_str());
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back((int)i);
    }
    _navTitle = "Bookmarks";
    _navKind = NavKind::BOOKMARKS;
    _navCursor = 0;
    _mode = Mode::NAV;
  }

  void jumpToBookmark(const BookmarkEntry& b) {
    pushPosition();
    _pendingAnchor.clear();
    _pendingOffset = -1;
    if (openSpine(b.computedSpineIndex, b.hasVisibleTextOffset ? 0 : b.computedChapterProgress)) {
      if (b.hasVisibleTextOffset) {
        _pendingOffset = b.visibleTextOffset;
        tryResolvePendingOffset();
      }
      markNav();
    }
    _mode = Mode::READING;
  }

  // Go-to-percent jump in flight: the in-spine fraction applies once layout
  // is complete (a fraction of a moving watermark would land wrong).
  float _pendingPercentFrac = -1.0f;

  // Ported from upstream EpubReaderActivity::jumpToPercent (byte-cumulative
  // spine walk; the fractional remainder maps to a page after the build).
  void jumpToPercent(int percent) {
    if (!_epub) return;
    const size_t bookSize = _epub->getBookSize();
    if (bookSize == 0) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    size_t targetSize =
        (bookSize / 100) * static_cast<size_t>(percent) + (bookSize % 100) * static_cast<size_t>(percent) / 100;
    if (percent >= 100) targetSize = bookSize - 1;
    const int spineCount = _epub->getSpineItemsCount();
    if (spineCount == 0) return;
    int targetSpine = spineCount - 1;
    size_t prevCumulative = 0;
    for (int i = 0; i < spineCount; i++) {
      const size_t cumulative = _epub->getCumulativeSpineItemSize(i);
      if (targetSize <= cumulative) {
        targetSpine = i;
        prevCumulative = (i > 0) ? _epub->getCumulativeSpineItemSize(i - 1) : 0;
        break;
      }
    }
    const size_t cumulative = _epub->getCumulativeSpineItemSize(targetSpine);
    const size_t spineSize = (cumulative > prevCumulative) ? (cumulative - prevCumulative) : 0;
    float frac = (spineSize == 0) ? 0.0f : (float)(targetSize - prevCumulative) / (float)spineSize;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    pushPosition();
    _pendingAnchor.clear();
    _pendingOffset = -1;
    if (openSpine(targetSpine, 0)) {
      _pendingPercentFrac = frac;
      tryResolvePendingPercent();
      markNav();
    }
    _mode = Mode::READING;
  }

  void tryResolvePendingPercent() {
    if (_pendingPercentFrac < 0.0f || !_section || _section->isBuilding()) return;
    if (_section->pageCount > 0) {
      int page = (int)(_pendingPercentFrac * (float)(_section->pageCount - 1) + 0.5f);
      if (page < 0) page = 0;
      if (page >= _section->pageCount) page = _section->pageCount - 1;
      _section->currentPage = page;
      markNav();
    }
    _pendingPercentFrac = -1.0f;
  }

  void openPercentList() {
    if (!_epub || !_section) return;
    _navItems.clear();
    _navActions.clear();
    const int pageCount = _section->estimatedTotalPages();
    const float frac = pageCount > 0 ? (float)_section->currentPage / (float)pageCount : 0.0f;
    const int currentPercent = (int)(_epub->calculateProgress(_spine, frac) * 100.0f + 0.5f);
    for (int p = 0; p <= 100; p += 5) {
      char label[16];
      snprintf(label, sizeof(label), "%d%%", p);
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(p);
    }
    _navTitle = "Go to Percent";
    _navKind = NavKind::PERCENT;
    _navCursor = (currentPercent + 2) / 5;
    if (_navCursor > 20) _navCursor = 20;
    _mode = Mode::NAV;
  }

  // Upstream's end-of-book screen: continue with another book, or go home.
  void openEndOfBook() {
    _navItems.clear();
    _navActions.clear();
    for (int i = 0; i < (int)_books.size(); i++) {
      if (i == _cursor) continue;  // the book that just ended
      NavItem item;
      item.label = bookLabel(_books[i]);
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(i);
    }
    {
      NavItem item;
      item.label = "Book list";
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(-1);
    }
    {
      NavItem item;
      item.label = "Stay here";
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(-2);
    }
    _navTitle = "End of Book";
    _navKind = NavKind::EOB;
    _navCursor = 0;
    _mode = Mode::NAV;
  }

  // Resolve a pending visible-text-offset jump once layout has reached it.
  void tryResolvePendingOffset() {
    if (_pendingOffset < 0 || !_section) return;
    const uint32_t off = (uint32_t)_pendingOffset;
    if (_section->isBuilding() && !_section->buildReachedVisibleTextOffset(off)) return;
    if (auto pg = _section->getPageForVisibleTextOffset(off, true)) {
      _section->currentPage = *pg;
      _pendingOffset = -1;
      markNav();
    } else if (!_section->isBuilding()) {
      _pendingOffset = -1;  // fully laid out and still unknown: give up
    }
  }
  // Links present on the currently rendered page (captured during render).
  std::vector<FootnoteEntry> _pageLinks;
  // Anchor jump in flight: resolved as soon as the section's layout knows it.
  std::string _pendingAnchor;
  // Jump-back stack for link/TOC navigation ('b' restores).
  struct SavedPos {
    int spine;
    int page;
  };
  SavedPos _posStack[4];
  int _posDepth = 0;
  static constexpr int CROSSPOINT_MAX_BOOKS = 200;
  std::vector<String> _books;  // full paths under /books
  int _cursor = 0;
  char _pickerMsg[96] = "";  // last picker error, shown above the footer

  // Overflowing selected titles do one stepped sweep to the end and back
  // (e-ink can't marquee smoothly; each step is a partial refresh).
  int _marqueeByte = 0;
  uint8_t _marqueePhase = 0;  // 0 = scrolling forward, 1 = holding at end, 2 = done
  void resetMarquee() {
    _marqueeByte = 0;
    _marqueePhase = 0;
  }
  // Advance `n` UTF-8 codepoints from byte offset `from`.
  static int advanceCodepoints(const char* s, int from, int n) {
    int i = from;
    while (n > 0 && s[i]) {
      i++;
      while ((s[i] & 0xC0) == 0x80) i++;
      n--;
    }
    return i;
  }

  static String bookLabel(const String& path) {
    String s = path;
    if (s.startsWith("/books/")) s = s.substring(7);
    const int dot = s.lastIndexOf('.');
    if (dot > 0) s = s.substring(0, dot);
    return s;
  }

  int _txtCount = 0;  // .txt files seen in /books (served by the classic pager)

  bool scanBooks() {
    _books.clear();
    _txtCount = 0;
    File dir = SD.open("/books");
    if (!dir || !dir.isDirectory()) {
      snprintf(_status, sizeof(_status), "no /books folder on SD");
      if (dir) dir.close();
      return false;
    }
    for (File f = dir.openNextFile(); f && (int)_books.size() < CROSSPOINT_MAX_BOOKS; f = dir.openNextFile()) {
      String n = f.name();
      if (!f.isDirectory()) {
        if (n.endsWith(".epub") || n.endsWith(".EPUB")) {
          _books.push_back(String("/books/") + n);
        } else if (n.endsWith(".txt") || n.endsWith(".TXT")) {
          _txtCount++;
        }
      }
      f.close();
    }
    dir.close();
    std::sort(_books.begin(), _books.end(), [](const String& a, const String& b) { return a.compareTo(b) < 0; });
    if (_books.empty() && _txtCount == 0) {
      snprintf(_status, sizeof(_status), "no .epub or .txt in /books");
      return false;
    }
    return true;
  }

  // The picker shows one synthetic trailing row for the classic TXT pager
  // when the card carries .txt files.
  bool hasTxtRow() const { return _txtCount > 0 && _legacyTxtCb != nullptr; }
  int pickerRowCount() const { return (int)_books.size() + (hasTxtRow() ? 1 : 0); }

  // Resume state persisted across reboots (position, size, orientation).
  struct CrosspointResume {
    uint32_t magic;
    uint8_t version;
    uint8_t fontIdx;
    uint8_t landscape;  // orientation mode 0/1/2
    uint8_t pad;
    int32_t spine;
    int32_t page;
    char bookPath[160];
    // v2 additions (typography + night mode):
    uint8_t lineSpacing;
    uint8_t alignment;
    uint8_t extraParaSpacing;
    uint8_t hyphenation;
    uint8_t nightMode;
    uint8_t pad2[3];
  };
  static constexpr uint32_t CROSSPOINT_RESUME_MAGIC = 0x4D504F43;
  static constexpr const char* CROSSPOINT_RESUME_PATH = "/books/.crosspoint/resume.bin";
  static constexpr const char* CROSSPOINT_RESUME_TMP = "/books/.crosspoint/resume.tmp";

  // Per-book position sidecar path (same flattening as bookmark files).
  static std::string positionPathFor(const std::string& bookPath) {
    std::string name = std::string(bookPath).erase(0, 1);
    std::replace(name.begin(), name.end(), '/', '_');
    std::replace(name.begin(), name.end(), '\\', '_');
    const size_t lastDot = name.find_last_of('.');
    if (lastDot != std::string::npos) name.erase(lastDot);
    return std::string("/books/.crosspoint/positions/") + name + ".bin";
  }

  CrosspointResume buildResumeRecord() const {
    CrosspointResume r = {};
    r.magic = CROSSPOINT_RESUME_MAGIC;
    r.version = 2;
    r.fontIdx = (uint8_t)_fontIdx;
    r.landscape = _orient;  // 0/1/2 orientation mode
    r.spine = _spine;
    r.page = _section ? _section->currentPage : 0;
    if (_epub) strncpy(r.bookPath, _epub->getPath().c_str(), sizeof(r.bookPath) - 1);
    r.lineSpacing = _lineSpacing;
    r.alignment = _alignment;
    r.extraParaSpacing = _extraParaSpacing ? 1 : 0;
    r.hyphenation = _hyphenation ? 1 : 0;
    r.nightMode = _nightMode ? 1 : 0;
    return r;
  }

  static bool writeRecord(const char* path, const CrosspointResume& r) {
    HalFile f;
    if (!Storage.openFileForWrite("CPR", path, f)) return false;
    const bool ok = f.write(&r, sizeof(r)) == sizeof(r);
    f.close();
    return ok;
  }

  static bool readRecord(const char* path, CrosspointResume& r) {
    if (!Storage.exists(path)) return false;
    HalFile f;
    if (!Storage.openFileForRead("CPR", path, f)) return false;
    const int got = f.read(&r, sizeof(r));
    f.close();
    return got == (int)sizeof(r) && r.magic == CROSSPOINT_RESUME_MAGIC && r.version == 2 && r.spine >= 0 &&
           r.spine < 32767 && r.page >= 0 && r.page < 65535;
  }

  // Persist the reading state twice: a per-book position sidecar (positions
  // are per book and never overwritten by reading something else) and the
  // global record (typography prefs + which book to reopen on launch).
  void saveResume() {
    if (!_epub) return;
    const CrosspointResume r = buildResumeRecord();
    _cachedResumeChecked = false;  // picker's cached copy is now stale
    Storage.mkdir("/books/.crosspoint/positions/");
    writeRecord(positionPathFor(std::string(_epub->getPath())).c_str(), r);
    // Global record: write-then-rename so a brown-out mid-write can't truncate
    // the only copy. FATFS rename fails when the destination exists, so the
    // old record is removed first; loadResumeRecord() falls back to the tmp
    // file to cover a power cut in the remove-to-rename window.
    HalFile f;
    if (Storage.openFileForWrite("CPR", CROSSPOINT_RESUME_TMP, f)) {
      const bool ok = f.write(&r, sizeof(r)) == sizeof(r);
      f.close();
      if (ok) {
        if (!Storage.rename(CROSSPOINT_RESUME_TMP, CROSSPOINT_RESUME_PATH)) {
          Storage.remove(CROSSPOINT_RESUME_PATH);
          if (!Storage.rename(CROSSPOINT_RESUME_TMP, CROSSPOINT_RESUME_PATH)) {
            Serial.println("[CPR] resume record rename failed");
          }
        }
      }
    }
  }

  // Position writes are debounced: navigation marks the record dirty and
  // poll() flushes it once the reader has been idle briefly and no section
  // build is running (a mid-build save would persist a page number clamped to
  // the build watermark instead of the real target).
  bool _resumeDirty = false;
  unsigned long _lastNavMs = 0;
  void markNav() {
    _resumeDirty = true;
    _lastNavMs = millis();
  }
  void flushResume() {
    if (!_resumeDirty) return;
    saveResume();
    _resumeDirty = false;
  }

  // Returns true and fills `r` when a valid resume record exists, regardless
  // of which book it names. The tmp file covers a power cut between
  // saveResume's remove and rename.
  bool loadResumeRecord(CrosspointResume& r) {
    for (const char* path : {CROSSPOINT_RESUME_PATH, CROSSPOINT_RESUME_TMP}) {
      if (!Storage.exists(path)) continue;
      HalFile f;
      if (!Storage.openFileForRead("CPR", path, f)) continue;
      const int got = f.read(&r, sizeof(r));
      f.close();
      if (got == (int)sizeof(r) && r.magic == CROSSPOINT_RESUME_MAGIC && r.version == 2 && r.spine >= 0 &&
          r.spine < 32767 && r.page >= 0 && r.page < 65535) {
        return true;
      }
    }
    return false;
  }

  // Paths compare over the stored (possibly truncated) length so books with
  // very long filenames still match their own record.
  static bool resumeMatches(const CrosspointResume& r, const char* bookPath) {
    return strncmp(r.bookPath, bookPath, sizeof(r.bookPath) - 1) == 0;
  }

  bool loadResume(const char* bookPath, CrosspointResume& r) {
    return loadResumeRecord(r) && resumeMatches(r, bookPath);
  }

  // Cached copy for the picker: reading the record from SD on every list
  // render adds visible latency to cursor movement.
  CrosspointResume _cachedResume = {};
  bool _cachedResumeValid = false;
  bool _cachedResumeChecked = false;
  bool cachedResumeRecord(CrosspointResume& r) {
    if (!_cachedResumeChecked) {
      _cachedResumeValid = loadResumeRecord(_cachedResume);
      _cachedResumeChecked = true;
    }
    if (_cachedResumeValid) r = _cachedResume;
    return _cachedResumeValid;
  }

  // Orientation + viewport in one place. On the native-portrait GDEQ031T10,
  // the engine's LandscapeCounterClockwise is the identity (logical 240x320);
  // Portrait applies a 90-degree rotation (logical 320x240) and
  // PortraitInverted its 180-degree flip -- the enum names assume the
  // native-landscape Xteink panels. The blit is unaffected: the engine
  // framebuffer stays in physical panel space either way.
  void applySpecGeometry() {
    _renderer->setOrientation(_orient == 0   ? GfxRenderer::LandscapeCounterClockwise
                              : _orient == 1 ? GfxRenderer::Portrait
                                             : GfxRenderer::PortraitInverted);
    _spec.fontId = CROSSPOINT_FONT_SIZES[_fontIdx];
    // Upstream NotoSerif line-compression table (CrossPointSettings.cpp:267).
    static constexpr float LINE_COMPRESSIONS[] = {0.95f, 1.0f, 1.1f, 1.2f};
    _spec.lineCompression = LINE_COMPRESSIONS[_lineSpacing & 3];
    _spec.extraParagraphSpacing = _extraParaSpacing;
    _spec.paragraphAlignment = _alignment;
    _spec.hyphenationEnabled = _hyphenation;
    _spec.embeddedStyle = true;
    const int footerH = _renderer->getLineHeight(6) + 2;
    _spec.viewportWidth = _renderer->getScreenWidth() - 2 * CROSSPOINT_MARGIN;
    _spec.viewportHeight = _renderer->getScreenHeight() - 2 * CROSSPOINT_MARGIN - footerH;
  }

  // Rebuild the section for a changed spec, landing back on the same content
  // via the re-pagination-immune visible-text offset.
  void applySpecChangeKeepingPosition() {
    int64_t keep = -1;
    if (_section) {
      if (auto off = _section->getVisibleTextOffsetForPage((uint16_t)_section->currentPage)) keep = *off;
    }
    applySpecGeometry();
    if (openSpine(_spine, 0) && keep >= 0) {
      _pendingOffset = keep;
      tryResolvePendingOffset();
    }
    markNav();
  }

  void initEngineOnce() {
    if (_renderer) return;
    Storage.begin();
    HalDisplay& hal = crosspointHalDisplay();
    hal.begin();
    _renderer = new GfxRenderer(hal);
    _renderer->begin();
    // GDEQ031T10 is native-portrait; LandscapeCounterClockwise is the identity
    // transform => logical 240x320 portrait. (The enum names assume the
    // native-landscape Xteink panels the engine grew up on.)
    // The built-in Noto fonts are DEFLATE-compressed; glyph draws go through
    // FontCacheManager -> FontDecompressor (mirrors crosspoint src/main.cpp:311-315).
    // Without this wiring every glyph returns null and pages render blank.
    static FontDecompressor readerFontDecompressor;
    static FontCacheManager readerFontCacheManager(_renderer->getFontMap(), _renderer->getSdCardFonts());
    if (!readerFontDecompressor.init()) {
      snprintf(_status, sizeof(_status), "font decompressor init failed");
    }
    readerFontCacheManager.setFontDecompressor(&readerFontDecompressor);
    _renderer->setFontCacheManager(&readerFontCacheManager);
    // Reader size ramp: NotoSerif regenerated at 8/9/10pt for this 129-PPI
    // panel (stock crosspoint fonts start at 12pt, baked for ~220-PPI glass).
    // Font id == point size; 'f' cycles through CROSSPOINT_FONT_SIZES.
#define CROSSPOINT_REG_FAMILY(sz)                                                             \
    {                                                                                  \
      static EpdFont reg(&notoserif_##sz##_regular);                                   \
      static EpdFont bold(&notoserif_##sz##_bold);                                     \
      static EpdFont italic(&notoserif_##sz##_italic);                                 \
      static EpdFont boldItalic(&notoserif_##sz##_bolditalic);                         \
      static EpdFontFamily family(&reg, &bold, &italic, &boldItalic);                  \
      _renderer->insertFont(sz, family);                                               \
    }
    CROSSPOINT_REG_FAMILY(6)
    CROSSPOINT_REG_FAMILY(7)
    CROSSPOINT_REG_FAMILY(8)
    CROSSPOINT_REG_FAMILY(9)
    CROSSPOINT_REG_FAMILY(10)
    CROSSPOINT_REG_FAMILY(12)
#undef CROSSPOINT_REG_FAMILY
    applySpecGeometry();
  }

  bool openBookAt(int idx) {
    if (idx < 0 || idx >= (int)_books.size()) return false;
    flushResume();  // persist the outgoing book's position before switching
    ImageBlock::setExtractor(nullptr, nullptr);  // never leave a stale Epub* behind
    const String& path = _books[idx];
    _cursor = idx;
    _section.reset();
    Storage.ensureDirectoryExists("/books/.crosspoint");
    _epub = std::make_shared<Epub>(std::string(path.c_str()), std::string("/books/.crosspoint"));
    if (!_epub->load(true)) {
      snprintf(_status, sizeof(_status), "epub load failed: %s", path.c_str());
      _epub.reset();
      return false;
    }
    BookmarkFile::load(std::string(path.c_str()), _bookmarks);
    // Images are lazily pulled from the zip on first visit to their page;
    // without this extractor callback every image renders as an empty
    // placeholder frame (mirrors EpubReaderActivity.cpp:186-189).
    ImageBlock::clearSessionRenderFailures();
    ImageBlock::setExtractor(_epub.get(), [](void* ctx, const char* src, const char* dest) {
      return static_cast<Epub*>(ctx)->extractItemToFile(src, dest);
    });
    // Restore this book's own saved position (per-book sidecar; falls back to
    // the global record when it names this book -- the pre-sidecar migration
    // path). Typography prefs are global and already applied.
    CrosspointResume r;
    bool havePos = readRecord(positionPathFor(std::string(path.c_str())).c_str(), r) && resumeMatches(r, path.c_str());
    if (!havePos) havePos = loadResume(path.c_str(), r);
    if (havePos && openSpine(r.spine, r.page)) {
      _mode = Mode::READING;
      return true;
    }
    // No saved position (or its spine is gone): start at the book's text.
    const int start = _epub->getSpineIndexForTextReference();
    if (!openSpine(start >= 0 ? start : 0, 0)) return false;
    _mode = Mode::READING;
    return true;
  }

  bool openSpine(int idx, int page) {
    if (!_epub || idx < 0 || idx >= _epub->getSpineItemsCount()) return false;
    _spine = idx;
    _section.reset(new Section(_epub, idx, *_renderer));
    if (!_section->loadSectionFile(_spec)) {
      if (!_section->startBuild(_spec)) {
        snprintf(_status, sizeof(_status), "section build failed (spine %d)", idx);
        _section.reset();
        return false;
      }
    } else if (_section->isPartial()) {
      // A partial file (build suspended by a previous session or a chapter
      // switch) loads with isBuilding()==false and pageCount at the suspend
      // watermark. Resume the build so the rest of the chapter lays out and
      // the render clamp keeps deferring to the real page count.
      _section->startBuild(_spec);
    }
    _section->currentPage = page;
    return true;
  }

  // Resolve a pending anchor jump once the section's layout can answer it
  // (findAnchor covers both the in-progress build and the on-disk map).
  void tryResolvePendingAnchor() {
    if (_pendingAnchor.empty() || !_section) return;
    if (auto pg = _section->findAnchor(_pendingAnchor)) {
      _section->currentPage = *pg;
      _pendingAnchor.clear();
      markNav();
    } else if (!_section->isBuilding()) {
      _pendingAnchor.clear();  // fully laid out and still unknown: give up
    }
  }

  void pushPosition() {
    if (_posDepth >= 4 || !_section) return;
    _posStack[_posDepth++] = {_spine, _section->currentPage};
  }

  // Follow a link href or TOC entry (mirrors EpubReaderActivity::navigateToHref).
  void followNavItem(const NavItem& item) {
    if (!_epub) return;
    int target;
    std::string anchor;
    if (item.spineIdx >= 0) {
      target = item.spineIdx;
      anchor = item.anchor.c_str();
    } else {
      const std::string hrefStr(item.href.c_str());
      const auto hashPos = hrefStr.find('#');
      if (hashPos != std::string::npos && hashPos + 1 < hrefStr.size()) {
        anchor = hrefStr.substr(hashPos + 1);
      }
      const bool sameFile = !hrefStr.empty() && hrefStr[0] == '#';
      target = sameFile ? _spine : _epub->resolveHrefToSpineIndex(hrefStr);
      if (target < 0) {
        snprintf(_status, sizeof(_status), "link target not found");
        _mode = Mode::READING;
        return;
      }
    }
    pushPosition();
    if (openSpine(target, 0)) {
      _pendingAnchor = std::move(anchor);
      tryResolvePendingAnchor();
      markNav();
    }
    _mode = Mode::READING;
  }

  void openLinksList() {
    if (_pageLinks.empty()) return;
    // Upstream auto-follows when the page has exactly one footnote link.
    if (_pageLinks.size() == 1) {
      NavItem item;
      item.href = _pageLinks[0].href;
      item.spineIdx = -1;
      followNavItem(item);
      return;
    }
    _navItems.clear();
    _navActions.clear();
    for (const auto& fn : _pageLinks) {
      NavItem item;
      item.label = fn.number[0] ? String(fn.number) : String(fn.href);
      item.href = fn.href;
      item.spineIdx = -1;
      _navItems.push_back(item);
    }
    _navTitle = "Footnotes";  // upstream's name for the page-link list
    _navKind = NavKind::LINKS;
    _navCursor = 0;
    _mode = Mode::NAV;
  }

  void openTocList() {
    if (!_epub || _epub->getTocItemsCount() == 0) return;
    _navItems.clear();
    _navActions.clear();
    const int n = _epub->getTocItemsCount();
    for (int i = 0; i < n && i < 200; i++) {
      const auto toc = _epub->getTocItem(i);
      NavItem item;
      // Indent nested levels so chapter/section structure reads at a glance.
      String pad;
      for (int l = 0; l < toc.level && l < 4; l++) pad += "  ";
      item.label = pad + toc.title.c_str();
      item.spineIdx = toc.spineIndex >= 0 ? toc.spineIndex : 0;
      item.anchor = toc.anchor.c_str();
      _navItems.push_back(item);
    }
    _navTitle = "Select Chapter";  // upstream menu wording
    _navKind = NavKind::TOC;
    _navCursor = 0;
    _mode = Mode::NAV;
  }

  void addMenuEntry(const char* label, MenuAction action) {
    NavItem item;
    item.label = label;
    item.spineIdx = -1;
    _navItems.push_back(item);
    _navActions.push_back(action);
  }

  // The reader menu, mirroring upstream EpubReaderMenuActivity's entry order
  // (entries this port doesn't implement are omitted).
  void openReaderMenu() {
    _navItems.clear();
    _navActions.clear();
    if (_epub && _epub->getTocItemsCount() > 0) addMenuEntry("Select Chapter", MA_CHAPTERS);
    if (!_pageLinks.empty()) addMenuEntry("Footnotes", MA_FOOTNOTES);
    if (!_bookmarks.empty()) addMenuEntry("Bookmarks", MA_BOOKMARKS);
    addMenuEntry(_curPageBookmarked ? "Remove Bookmark" : "Toggle Bookmark", MA_TOGGLE_BOOKMARK);
    addMenuEntry("Text Settings", MA_TEXT);
    addMenuEntry(_nightMode ? "Night Mode: On" : "Night Mode: Off", MA_NIGHT);
    addMenuEntry("Orientation", MA_ORIENT);
    addMenuEntry("Go to Percent", MA_PERCENT);
    addMenuEntry("Book List", MA_LIST);
    addMenuEntry("Go Home", MA_HOME);
    addMenuEntry("Delete Cache", MA_CACHE);
    _navTitle = "Menu";
    _navKind = NavKind::MENU;
    _navCursor = 0;
    _mode = Mode::NAV;
  }

  // Text Settings submenu: every row shows its current value, mirroring
  // upstream's settings screen. Selections rebuild the layout in place.
  // Cursor position to restore when re-entering the Text Settings submenu
  // (toggles and option sublists must not bounce the cursor back to the top).
  int _textMenuCursor = 0;

  void openTextSettingsMenu() {
    _navItems.clear();
    _navActions.clear();
    static const char* SPACING_NAMES[] = {"Tight", "Normal", "Wide", "Extra Wide"};
    static const char* ALIGN_NAMES[] = {"Justified", "Left", "Center", "Right", "Book Style"};
    char label[48];
    snprintf(label, sizeof(label), "Font Size: %d pt", CROSSPOINT_FONT_SIZES[_fontIdx]);
    addMenuEntry(label, MA_TS_SIZE);
    snprintf(label, sizeof(label), "Line Spacing: %s", SPACING_NAMES[_lineSpacing & 3]);
    addMenuEntry(label, MA_TS_SPACING);
    snprintf(label, sizeof(label), "Paragraph Spacing: %s", _extraParaSpacing ? "On" : "Off");
    addMenuEntry(label, MA_TS_PARA);
    snprintf(label, sizeof(label), "Alignment: %s", ALIGN_NAMES[_alignment < 5 ? _alignment : 0]);
    addMenuEntry(label, MA_TS_ALIGN);
    snprintf(label, sizeof(label), "Hyphenation: %s", _hyphenation ? "On" : "Off");
    addMenuEntry(label, MA_TS_HYPH);
    _navTitle = "Text Settings";
    _navKind = NavKind::TEXTMENU;
    _navCursor = _textMenuCursor < (int)_navItems.size() ? _textMenuCursor : 0;
    _mode = Mode::NAV;
  }

  void openSpacingList() {
    _navItems.clear();
    _navActions.clear();
    static const char* NAMES[] = {"Tight", "Normal", "Wide", "Extra Wide"};
    for (int i = 0; i < 4; i++) {
      String label = NAMES[i];
      if (i == _lineSpacing) label += "  *";
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(i);
    }
    _navTitle = "Line Spacing";
    _navKind = NavKind::SPACING;
    _navCursor = _lineSpacing;
    _mode = Mode::NAV;
  }

  void openAlignList() {
    _navItems.clear();
    _navActions.clear();
    static const char* NAMES[] = {"Justified", "Left", "Center", "Right", "Book Style"};
    for (int i = 0; i < 5; i++) {
      String label = NAMES[i];
      if (i == _alignment) label += "  *";
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(i);
    }
    _navTitle = "Alignment";
    _navKind = NavKind::ALIGN;
    _navCursor = _alignment;
    _mode = Mode::NAV;
  }

  void openFontList() {
    _navItems.clear();
    _navActions.clear();
    // Present sizes in ascending order; map back to the cycle array on select.
    static constexpr int ASCENDING[] = {6, 7, 8, 9, 10, 12};
    for (int i = 0; i < CROSSPOINT_FONT_SIZE_COUNT; i++) {
      char label[24];
      snprintf(label, sizeof(label), "%d pt%s", ASCENDING[i],
               ASCENDING[i] == CROSSPOINT_FONT_SIZES[_fontIdx] ? "  *" : "");
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(ASCENDING[i]);
      if (ASCENDING[i] == CROSSPOINT_FONT_SIZES[_fontIdx]) _navCursor = i;
    }
    _navTitle = "Text Settings";
    _navKind = NavKind::FONT;
    _mode = Mode::NAV;
  }

  void openOrientList() {
    _navItems.clear();
    _navActions.clear();
    static const char* NAMES[] = {"Portrait", "Landscape", "Landscape flipped"};
    for (int i = 0; i < 3; i++) {
      String label = NAMES[i];
      if (i == _orient) label += "  *";
      NavItem item;
      item.label = label;
      item.spineIdx = -1;
      _navItems.push_back(item);
      _navActions.push_back(i);
    }
    _navTitle = "Orientation";
    _navKind = NavKind::ORIENT;
    _navCursor = _orient;
    _mode = Mode::NAV;
  }

  void performMenuAction(int action) {
    switch (action) {
      case MA_CHAPTERS:
        openTocList();
        break;
      case MA_FOOTNOTES:
        openLinksList();
        break;
      case MA_BOOKMARKS:
        openBookmarksList();
        break;
      case MA_TOGGLE_BOOKMARK:
        toggleBookmark();
        _mode = Mode::READING;
        break;
      case MA_PERCENT:
        openPercentList();
        break;
      case MA_TEXT:
        _textMenuCursor = 0;  // fresh entry from the reader menu
        openTextSettingsMenu();
        break;
      case MA_NIGHT:
        _nightMode = !_nightMode;
        markNav();
        _mode = Mode::READING;
        break;
      case MA_ORIENT:
        openOrientList();
        break;
      case MA_TS_SIZE:
        openFontList();
        break;
      case MA_TS_SPACING:
        openSpacingList();
        break;
      case MA_TS_PARA:
        _extraParaSpacing = !_extraParaSpacing;
        applySpecChangeKeepingPosition();
        openTextSettingsMenu();  // stay in the submenu with the updated value
        break;
      case MA_TS_ALIGN:
        openAlignList();
        break;
      case MA_TS_HYPH:
        _hyphenation = !_hyphenation;
        applySpecChangeKeepingPosition();
        openTextSettingsMenu();
        break;
      case MA_CACHE:
        if (_epub) {
          const int spine = _spine;
          _section.reset();
          _epub->clearCache();
          _epub->setupCacheDir();
          openSpine(spine, 0);
          markNav();
        }
        _mode = Mode::READING;
        break;
      case MA_LIST:
        flushResume();
        scanBooks();
        if (_cursor >= (int)_books.size()) _cursor = 0;
        _mode = Mode::PICKING;
        resetMarquee();
        break;
      case MA_HOME:
        flushResume();
        _mode = Mode::READING;
        if (_exitCb) _exitCb();
        break;
    }
  }

  // Help overlay: a scaled preview of the panel showing where the tap zones
  // fall in the current orientation, with the key reference in clear space
  // below it. Any key or tap returns to where '?' was pressed.
  //
  // The diagram is deliberately NOT drawn at the zones' real full-screen
  // boundaries: those borders run the whole height of the panel and print
  // straight through the key list, which made the overlay unreadable.
  int renderHelp(GxEPDDisplay& gx) {
    applySpecGeometry();
    const int w = _renderer->getScreenWidth();
    const int h = _renderer->getScreenHeight();
    _renderer->clearScreen();

    // Key reference: short lines so the 240px portrait width fits them at 6pt.
    static const char* LINES[] = {
        "n/d/s/space next   p/a/w prev",
        "shift+p/n chapter   b back-jump",
        "enter or center tap = menu",
        "t toc  l links  f size  r rotate",
        "q home   o book list   ? help",
        "lists: w/s move, enter, q back",
        "swipe across a list = back",
    };
    const int lineCount = (int)(sizeof(LINES) / sizeof(LINES[0]));
    const int lineH = _renderer->getLineHeight(6) + 1;
    const int keysH = lineH * lineCount;
    const int titleH = _renderer->getLineHeight(9) + 2;
    const int topPad = 4;
    const int gap = 8;

    _renderer->drawCenteredText(9, topPad, "Tap zones", true, EpdFontFamily::BOLD);

    // Mini panel: keep the real aspect ratio so the thirds land where they
    // actually land, then fit it into whatever height the key list leaves.
    int diagH = h - keysH - titleH - topPad - gap;
    int diagW = h > 0 ? diagH * w / h : 0;
    if (diagW > w - 16) {
      diagW = w - 16;
      diagH = w > 0 ? diagW * h / w : 0;
    }
    if (diagH >= 40 && diagW >= 40) {
      const int dx = (w - diagW) / 2;
      const int dy = topPad + titleH;
      const int zw = diagW / 3;
      const int zh = diagH / 3;
      // Outer thirds page-turn; the center box opens the reader menu. The
      // middle column's top and bottom thirds are dead zones.
      _renderer->drawRect(dx, dy, diagW, diagH, true);
      _renderer->drawRect(dx, dy, zw, diagH, true);
      _renderer->drawRect(dx + diagW - zw, dy, zw, diagH, true);
      _renderer->drawRect(dx + zw, dy + zh, diagW - 2 * zw, diagH - 2 * zh, true);
      // Zone labels, centered in their zone and skipped if the zone is too
      // narrow to hold them at this diagram size.
      const int labelY = dy + (diagH - _renderer->getLineHeight(6)) / 2;
      drawZoneLabel("prev", dx, zw, labelY);
      drawZoneLabel("next", dx + diagW - zw, zw, labelY);
      drawZoneLabel("menu", dx + zw, diagW - 2 * zw, labelY);
    }

    int y = h - keysH - 2;
    for (const char* line : LINES) {
      _renderer->drawText(6, 6, y, line, true);
      y += lineH;
    }
    blit(gx);
    return 60000;
  }

  // Center a 6pt zone label inside [zoneX, zoneX + zoneW), dropping it when it
  // would spill past the zone's borders.
  void drawZoneLabel(const char* label, int zoneX, int zoneW, int y) {
    const int textW = _renderer->getTextWidth(6, label);
    if (textW > zoneW - 4) return;
    _renderer->drawText(6, zoneX + (zoneW - textW) / 2, y, label, true);
  }

  // Nav list: same visual language as the book list, no marquee/star.
  int renderNavList(GxEPDDisplay& gx) {
    applySpecGeometry();
    const int screenW = _renderer->getScreenWidth();
    const int screenH = _renderer->getScreenHeight();
    _renderer->clearScreen();
    const int fontId = _spec.fontId;
    _renderer->drawText(fontId, CROSSPOINT_MARGIN, CROSSPOINT_MARGIN, _navTitle, true, EpdFontFamily::BOLD);
    const int rowH = _renderer->getLineHeight(fontId) + 4;
    const int listTop = CROSSPOINT_MARGIN + rowH + 2;
    const int maxRows = (screenH - listTop - 34) / rowH;
    const int first = (_navCursor >= maxRows) ? _navCursor - maxRows + 1 : 0;
    const int cursorIndent = _renderer->getTextWidth(fontId, "> ", EpdFontFamily::BOLD);
    const int rowMaxWidth = screenW - 2 * CROSSPOINT_MARGIN - cursorIndent;
    for (int i = first; i < (int)_navItems.size() && i - first < maxRows; i++) {
      const int y = listTop + (i - first) * rowH;
      const EpdFontFamily::Style style = i == _navCursor ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string fitted = _renderer->truncatedText(fontId, _navItems[i].label.c_str(), rowMaxWidth, style);
      if (i == _navCursor) _renderer->drawText(fontId, CROSSPOINT_MARGIN, y, ">", true, EpdFontFamily::BOLD);
      _renderer->drawText(fontId, CROSSPOINT_MARGIN + cursorIndent, y, fitted.c_str(), true, style);
    }
    char footer[64];
    snprintf(footer, sizeof(footer), "%d/%d  w/s=move  enter=go  q=back", _navCursor + 1, (int)_navItems.size());
    _renderer->drawText(6, CROSSPOINT_MARGIN, screenH - _renderer->getLineHeight(6) - 1, footer, true);
    blit(gx);
    return 60000;
  }

  // Book list: engine-rendered rows, '>' cursor, '*' on the last-read book.
  // Always drawn in portrait (the picker predates any book's orientation).
  int renderPicker(GxEPDDisplay& gx) {
    // The list honors the reading orientation ('r' works here) and renders in
    // the user's selected reading font, so the picker matches the book they
    // were just in.
    applySpecGeometry();
    const int screenW = _renderer->getScreenWidth();
    const int screenH = _renderer->getScreenHeight();
    _renderer->clearScreen();
    const int fontId = _spec.fontId;
    _renderer->drawText(fontId, CROSSPOINT_MARGIN, CROSSPOINT_MARGIN, "Books", true, EpdFontFamily::BOLD);
    const int rowH = _renderer->getLineHeight(fontId) + 4;
    const int listTop = CROSSPOINT_MARGIN + rowH + 2;
    const int maxRows = (screenH - listTop - 34) / rowH;
    const int first = (_cursor >= maxRows) ? _cursor - maxRows + 1 : 0;
    // One resume read per render (not per row): only the record's book gets a
    // '*', so read the record once and match paths in memory.
    CrosspointResume r;
    int lastReadIdx = -1;
    if (cachedResumeRecord(r)) {
      for (int i = 0; i < (int)_books.size(); i++) {
        if (resumeMatches(r, _books[i].c_str())) {
          lastReadIdx = i;
          break;
        }
      }
    }
    const int cursorIndent = _renderer->getTextWidth(fontId, "> ", EpdFontFamily::BOLD);
    const int rowMaxWidth = screenW - 2 * CROSSPOINT_MARGIN - cursorIndent;
    int nextMs = 60000;
    for (int i = first; i < pickerRowCount() && i - first < maxRows; i++) {
      const int y = listTop + (i - first) * rowH;
      String label;
      if (i < (int)_books.size()) {
        label = bookLabel(_books[i]);
        if (i == lastReadIdx) label = label + " *";
      } else {
        label = "TXT files (classic reader)";
      }
      const EpdFontFamily::Style style = i == _cursor ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      std::string fitted = _renderer->truncatedText(fontId, label.c_str(), rowMaxWidth, style);
      if (i == _cursor && fitted != label.c_str()) {
        // Overflowing selected title: stepped sweep to the end and back so the
        // whole name can be read, then rest at the ellipsized start.
        if (_marqueePhase == 0) {
          const bool tailFits =
              _renderer->getTextWidth(fontId, label.c_str() + _marqueeByte, style) <= rowMaxWidth;
          if (tailFits) {
            fitted = std::string(label.c_str() + _marqueeByte);  // end frame
            _marqueePhase = 1;
            nextMs = 1800;  // hold the end a beat, then snap back
          } else {
            fitted = _renderer->truncatedText(fontId, label.c_str() + _marqueeByte, rowMaxWidth, style);
            _marqueeByte = advanceCodepoints(label.c_str(), _marqueeByte, 4);
            nextMs = 1200;
          }
        } else if (_marqueePhase == 1) {
          // Snap back to the ellipsized start (already in `fitted`) and rest.
          _marqueeByte = 0;
          _marqueePhase = 2;
        }
        // phase 2: resting at the ellipsized start
      }
      if (i == _cursor) _renderer->drawText(fontId, CROSSPOINT_MARGIN, y, ">", true, EpdFontFamily::BOLD);
      _renderer->drawText(fontId, CROSSPOINT_MARGIN + cursorIndent, y, fitted.c_str(), true, style);
    }
    if (_pickerMsg[0]) {
      _renderer->drawText(6, CROSSPOINT_MARGIN, screenH - 2 * (_renderer->getLineHeight(6) + 1), _pickerMsg, true);
    }
    char footer[64];
    snprintf(footer, sizeof(footer), "%d/%d  w/s=move  enter=open  q=exit", _cursor + 1, pickerRowCount());
    _renderer->drawText(6, CROSSPOINT_MARGIN, screenH - _renderer->getLineHeight(6) - 1, footer, true);
    blit(gx);  // content-tracked: pushes whenever the list pixels change
    return nextMs;
  }

  void blit(GxEPDDisplay& gx) {
    HalDisplay& hal = crosspointHalDisplay();
    const uint8_t* fb = hal.getFrameBuffer();
    if (!fb) return;
    // Engine framebuffer: 1bpp MSB-first, set bit = white (GxEPD2 convention).
    // The tracked blit hashes the buffer into the frame CRC, so endFrame()
    // pushes to the panel exactly when the page's pixels changed — including
    // a mid-build tick where the page appears under an unchanged footer.
    // Ink inverts for Meck's dark mode XOR the reader's own Night Mode (the
    // engine always lays out black-on-white).
    gx.drawFrameRawTracked(fb, gx.isDarkMode() ^ _nightMode);
    hal.clearDirty();
  }

public:
  CrosspointReaderScreen(std::function<void()> exitCb, std::function<void()> legacyTxtCb)
      : _exitCb(std::move(exitCb)), _legacyTxtCb(std::move(legacyTxtCb)) {}

  int orientationMode() const { return _orient; }  // 0 portrait, 1 landscape, 2 flipped
  // List-style touch handling applies to every list mode (books, links, TOC).
  bool isPicking() const { return _ready && _mode != Mode::READING; }
  // Set when enter() finds only .txt books: the caller should route to the
  // classic TXT pager instead of showing this screen.
  bool wantsLegacyTxt() const { return _wantsLegacyTxt; }

  void enter(DisplayDriver& d) {
    (void)d;
    initEngineOnce();
    _wantsLegacyTxt = false;
    if (_ready) {
      // Keep the open book's in-session state, but refresh the list when the
      // picker is what the user will see (the card may have changed).
      if (_mode == Mode::PICKING) {
        scanBooks();
        if (_cursor >= (int)_books.size()) _cursor = 0;
      }
      return;
    }
    if (!scanBooks()) return;
    if (_books.empty()) {
      // Only .txt books on the card: hand the whole visit to the classic
      // pager (the caller checks wantsLegacyTxt() right after enter()).
      _wantsLegacyTxt = hasTxtRow();
      return;
    }
    _ready = true;
    // Typography/orientation prefs are global: restore them from the last-read
    // record before any book opens, then go straight back into that book at
    // its own saved position; otherwise a lone book opens directly and
    // anything more shows the picker.
    CrosspointResume r;
    if (loadResumeRecord(r)) {
      _fontIdx = r.fontIdx < CROSSPOINT_FONT_SIZE_COUNT ? r.fontIdx : 0;
      _orient = r.landscape <= 2 ? r.landscape : 0;
      _lineSpacing = r.lineSpacing <= 3 ? r.lineSpacing : 1;
      _alignment = r.alignment <= 4 ? r.alignment : 0;
      _extraParaSpacing = r.extraParaSpacing != 0;
      _hyphenation = r.hyphenation != 0;
      _nightMode = r.nightMode != 0;
      applySpecGeometry();
      for (int i = 0; i < (int)_books.size(); i++) {
        if (resumeMatches(r, _books[i].c_str())) {
          if (openBookAt(i)) return;
          break;
        }
      }
    }
    if (pickerRowCount() == 1) {
      openBookAt(0);
    } else {
      _mode = Mode::PICKING;
      _cursor = 0;
      resetMarquee();
    }
  }

  void poll() override {
    // Advance an in-progress chapter build a little every loop tick. Pure
    // CPU+SD work, no display involvement -- the mesh loop runs between ticks
    // and renders stay on their own (slower) cadence. Paused while the picker
    // is up: a grinding build tick per loop iteration starves keyboard/touch
    // polling and makes list navigation feel seconds-slow.
    if (_ready && _mode == Mode::READING && _section && _section->isBuilding() && !_section->isBuildComplete()) {
      _section->buildSomeMore(2);
    }
    tryResolvePendingAnchor();
    tryResolvePendingOffset();
    tryResolvePendingPercent();
    if (_resumeDirty && millis() - _lastNavMs > 1500 && (!_section || !_section->isBuilding())) {
      flushResume();
    }
  }

  int render(DisplayDriver& d) override {
    GxEPDDisplay& gx = static_cast<GxEPDDisplay&>(d);
    if (_ready && _mode == Mode::HELP) return renderHelp(gx);
    if (_ready && _mode == Mode::PICKING) return renderPicker(gx);
    if (_ready && _mode == Mode::NAV) return renderNavList(gx);
    if (!_ready || !_section) {
      // Tracked raw text: feeds the frame CRC so endFrame() actually pushes.
      // An all-raw frame otherwise computes CRC 0, which equals the
      // invalidateFrameCRC() sentinel, and the panel never refreshes.
      gx.drawTextRawTracked(4, 20, "Crosspoint reader:", gx.rawFgColor());
      gx.drawTextRawTracked(4, 34, _status, gx.rawFgColor());
      return 60000;
    }
    // Clamp only once layout is settled: while an incremental build is running,
    // pageCount is a moving watermark, and clamping a resumed position against
    // it would drag the reader (and the next resume save) to the wrong page.
    // Until the build reaches the target, loadPage returns null and the page
    // area stays blank behind the "..." footer.
    if (!_section->isBuilding() && _section->pageCount > 0 && _section->currentPage >= _section->pageCount) {
      _section->currentPage = _section->pageCount - 1;
    }
    _renderer->clearScreen();
    std::unique_ptr<Page> page = _section->pageCount > 0 ? _section->loadPage(_section->currentPage) : nullptr;
    if (page) {
      page->render(*_renderer, _spec.fontId, CROSSPOINT_MARGIN, CROSSPOINT_MARGIN);
      _pageLinks = page->footnotes;  // enter / long-press opens these
    } else {
      _pageLinks.clear();
    }
    updateBookmarkFlag();
    // Status line mirroring upstream drawStatusBar: book title on the left,
    // "<bookmark#> page/chapterTotal  book%  <building...>" on the right.
    const int pageCount = _section->estimatedTotalPages();
    const float frac = pageCount > 0 ? (float)_section->currentPage / (float)pageCount : 0.0f;
    const int bookPercent = _epub ? (int)(_epub->calculateProgress(_spine, frac) * 100.0f + 0.5f) : 0;
    char stats[48];
    snprintf(stats, sizeof(stats), "%s%d/%u  %d%%%s", _curPageBookmarked ? "# " : "", _section->currentPage + 1,
             (unsigned)pageCount, bookPercent, _section->isBuilding() ? " ..." : "");
    const int screenW = _renderer->getScreenWidth();
    const int footerY = _renderer->getScreenHeight() - _renderer->getLineHeight(6) - 1;
    const int statsW = _renderer->getTextWidth(6, stats);
    const int titleMax = screenW - 2 * CROSSPOINT_MARGIN - statsW - 10;
    if (_epub && titleMax > 20) {
      const std::string title = _renderer->truncatedText(6, _epub->getTitle().c_str(), titleMax);
      _renderer->drawText(6, CROSSPOINT_MARGIN, footerY, title.c_str(), true);
    }
    _renderer->drawText(6, screenW - CROSSPOINT_MARGIN - statsW, footerY, stats, true);
    blit(gx);
    // Fast cadence only while a build is actually running (isBuildComplete is
    // never set for cache-served sections; keying on it would re-render a
    // cached page every 1.5s forever).
    return _section->isBuilding() ? 1500 : 60000;
  }

  bool handleInput(char c) override { return handleInputInner(c); }

private:
  bool handleInputInner(char c) {
    if (_mode == Mode::HELP) {
      _mode = _helpReturn;  // any key or tap dismisses help
      return true;
    }
    if (_ready && c == '?' && (_mode == Mode::READING || _mode == Mode::PICKING)) {
      _helpReturn = _mode;
      _mode = Mode::HELP;
      return true;
    }
    if (_ready && _mode == Mode::NAV) {
      if (c == KEY_CANCEL || c == 'q') {
        // Option sublists back out one level (matching upstream's popups);
        // everything else closes back to the page.
        if (_navKind == NavKind::FONT || _navKind == NavKind::SPACING || _navKind == NavKind::ALIGN) {
          openTextSettingsMenu();
        } else if (_navKind == NavKind::ORIENT || _navKind == NavKind::TEXTMENU) {
          openReaderMenu();
        } else {
          _mode = Mode::READING;
        }
        return true;
      }
      if ((c == KEY_UP || c == 'w') && _navCursor > 0) {
        _navCursor--;
        return true;
      }
      if ((c == KEY_DOWN || c == 's') && _navCursor + 1 < (int)_navItems.size()) {
        _navCursor++;
        return true;
      }
      if (c == KEY_ENTER || c == KEY_SELECT || c == KEY_RIGHT) {
        if (_navCursor >= (int)_navItems.size()) return true;
        switch (_navKind) {
          case NavKind::LINKS:
          case NavKind::TOC:
            followNavItem(_navItems[_navCursor]);
            break;
          case NavKind::TEXTMENU:
            _textMenuCursor = _navCursor;  // restored on return to this submenu
            performMenuAction(_navActions[_navCursor]);
            break;
          case NavKind::MENU:
            performMenuAction(_navActions[_navCursor]);
            break;
          case NavKind::SPACING:
            _lineSpacing = (uint8_t)_navActions[_navCursor];
            applySpecChangeKeepingPosition();
            _mode = Mode::READING;
            break;
          case NavKind::ALIGN:
            _alignment = (uint8_t)_navActions[_navCursor];
            applySpecChangeKeepingPosition();
            _mode = Mode::READING;
            break;
          case NavKind::BOOKMARKS:
            if (_navActions[_navCursor] < (int)_bookmarks.size()) {
              jumpToBookmark(_bookmarks[_navActions[_navCursor]]);
            }
            break;
          case NavKind::PERCENT:
            jumpToPercent(_navActions[_navCursor]);
            break;
          case NavKind::EOB: {
            const int action = _navActions[_navCursor];
            if (action >= 0) {
              if (openBookAt(action)) markNav();
            } else if (action == -1) {
              _mode = Mode::PICKING;
              resetMarquee();
            } else {
              _mode = Mode::READING;
            }
            break;
          }
          case NavKind::FONT: {
            const int size = _navActions[_navCursor];
            for (int i = 0; i < CROSSPOINT_FONT_SIZE_COUNT; i++) {
              if (CROSSPOINT_FONT_SIZES[i] == size) _fontIdx = i;
            }
            applySpecChangeKeepingPosition();
            _mode = Mode::READING;
            break;
          }
          case NavKind::ORIENT:
            _orient = (uint8_t)_navActions[_navCursor];
            applySpecChangeKeepingPosition();
            _mode = Mode::READING;
            break;
        }
        return true;
      }
      return false;
    }
    if (_ready && _mode == Mode::PICKING) {
      if (c == KEY_CANCEL || c == 'q') {
        if (_exitCb) _exitCb();
        return true;
      }
      if ((c == KEY_UP || c == 'w') && _cursor > 0) {
        _cursor--;
        _pickerMsg[0] = '\0';
        resetMarquee();
        return true;
      }
      if ((c == KEY_DOWN || c == 's') && _cursor + 1 < pickerRowCount()) {
        _cursor++;
        _pickerMsg[0] = '\0';
        resetMarquee();
        return true;
      }
      if (c == 'f') {
        // Font size applies to the list immediately and carries into books.
        _fontIdx = (_fontIdx + 1) % CROSSPOINT_FONT_SIZE_COUNT;
        applySpecGeometry();
        resetMarquee();
        markNav();
        return true;
      }
      if (c == 'r') {
        // Orientation applies to the list immediately and carries into books.
        _orient = (_orient + 1) % 3;
        applySpecGeometry();
        resetMarquee();
        markNav();
        return true;
      }
      if (c == KEY_ENTER || c == KEY_SELECT || c == KEY_RIGHT) {
        if (_cursor >= (int)_books.size()) {
          if (_legacyTxtCb) _legacyTxtCb();  // synthetic TXT row
        } else if (openBookAt(_cursor)) {
          _pickerMsg[0] = '\0';
          markNav();  // the opened book becomes the last-read record
        } else {
          snprintf(_pickerMsg, sizeof(_pickerMsg), "open failed: %s", bookLabel(_books[_cursor]).c_str());
        }
        return true;
      }
      return false;
    }
    if (c == KEY_CANCEL || c == 'q') {
      // Quit straight to the home screen; the position is flushed first so
      // nothing is ever lost. ('b' remains the jump-back for followed links —
      // q deliberately does NOT pop that stack: popping on exit used to save
      // a stale stacked position over the real one.)
      flushResume();
      if (_exitCb) _exitCb();
      return true;
    }
    if (c == 'o') {
      // Straight to the book list (fresh scan; the card may have changed).
      flushResume();
      scanBooks();
      if (_cursor >= (int)_books.size()) _cursor = 0;
      _mode = Mode::PICKING;
      resetMarquee();
      return true;
    }
    if (!_ready || !_section) return false;
    if (c == KEY_ENTER || c == KEY_SELECT) {
      // Confirm opens the reader menu, matching the Xteink experience
      // (center-tap and long-press land here too).
      openReaderMenu();
      return true;
    }
    if (c == 'l') {
      openLinksList();  // QWERTY accelerator; no-op when the page has no links
      return true;
    }
    if (c == 't') {
      openTocList();  // no-op when the book has no parsed TOC
      return true;
    }
    if (c == 'b') {
      // Jump back to where a followed link/TOC entry left from.
      if (_posDepth > 0) {
        _posDepth--;
        _pendingAnchor.clear();
        if (openSpine(_posStack[_posDepth].spine, _posStack[_posDepth].page)) markNav();
      }
      return true;
    }
    if (c == KEY_RIGHT || c == KEY_DOWN || c == KEY_NEXT || c == 'n' || c == 'd' || c == 's' || c == ' ') {
      _pendingAnchor.clear();  // manual navigation overrides an in-flight jump
      if (_section->currentPage + 1 < _section->pageCount) {
        _section->currentPage++;
        markNav();
      } else if (!_section->isBuilding()) {
        // Advance to the next chapter only once this section's layout is
        // settled. isBuilding() (not isBuildComplete()) is the right gate: a
        // section served from cache never runs a build, so its "complete"
        // flag stays false forever.
        if (_epub && _spine + 1 >= _epub->getSpineItemsCount()) {
          openEndOfBook();  // turned past the last page of the last chapter
        } else if (openSpine(_spine + 1, 0)) {
          markNav();
        }
      }
      return true;
    }
    if (c == KEY_LEFT || c == KEY_UP || c == KEY_PREV || c == 'p' || c == 'a' || c == 'w') {
      _pendingAnchor.clear();  // manual navigation overrides an in-flight jump
      if (_section->currentPage > 0) {
        _section->currentPage--;
        markNav();
      } else if (_spine > 0 && openSpine(_spine - 1, 0)) {
        markNav();
      }
      return true;
    }
    if (c == 'r') {
      // Cycle reading orientation: portrait -> landscape -> landscape flipped.
      // The spec change relayouts; the visible-text offset keeps the position.
      _orient = (_orient + 1) % 3;
      applySpecChangeKeepingPosition();
      return true;
    }
    if (c == 'f') {
      // Cycle reader font size; position is kept across the relayout.
      _fontIdx = (_fontIdx + 1) % CROSSPOINT_FONT_SIZE_COUNT;
      applySpecChangeKeepingPosition();
      return true;
    }
    if (c == 'c') {
      // Discard this book's section/image caches and rebuild from the EPUB
      // (recovery path for caches written by interrupted sessions).
      if (_epub) {
        const int spine = _spine;
        _section.reset();
        _epub->clearCache();
        _epub->setupCacheDir();
        openSpine(spine, 0);
        markNav();
      }
      return true;
    }
    // Chapter (spine) steps: the shifted siblings of the p/n page keys.
    // Upstream's '[' and ']' are unreachable here -- neither the T-Deck Pro
    // nor the Max keymap produces a bracket in any modifier layer.
    if (c == 'N') {
      if (openSpine(_spine + 1, 0)) markNav();
      return true;
    }
    if (c == 'P') {
      if (openSpine(_spine - 1, 0)) markNav();
      return true;
    }
    return false;
  }
};

#endif  // MECK_CROSSPOINT_READER
