#pragma once

// =============================================================================
// CrosspointPocScreen -- proof-of-concept EPUB reader over the vendored
// crosspoint engine (lib/crosspoint), replacing TextReaderScreen behind
// MECK_CROSSPOINT_POC.
//
// Deferred-push display model: the engine lays out and draws pages into the
// MeckHal HalDisplay's private 240x320 1-bpp framebuffer; render() blits that
// buffer into Meck's GxEPD2 frame at raw (native) resolution, so UITask keeps
// owning the panel refresh and mesh toasts still composite over book pages.
//
// Chapter pagination is incremental: buildSomeMore(2) per render tick, with
// render() returning a short interval until the build completes -- the mesh
// loop keeps running between ticks.
//
// Keys: right/'n'/space = next page, left/'p' = previous page,
//       ']' / '[' = next / previous chapter (spine item),
//       'q' / Esc = exit to home.
// =============================================================================

#ifdef MECK_CROSSPOINT_POC

#include <Epub.h>
#include <Epub/Page.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/Section.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <SD.h>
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

#include <functional>
#include <memory>

#define POC_MARGIN   8
#define POC_FOOTER_H 14

static constexpr int POC_FONT_SIZES[] = {9, 10, 12, 8};  // 'f' cycle order; default 9pt
static constexpr int POC_FONT_SIZE_COUNT = 4;

class CrosspointPocScreen : public UIScreen {
  std::function<void()> _exitCb;
  GfxRenderer* _renderer = nullptr;
  std::shared_ptr<Epub> _epub;
  std::unique_ptr<Section> _section;
  ReaderRenderSpec _spec;
  int _spine = 0;
  int _fontIdx = 0;
  bool _ready = false;
  char _status[96] = "not initialized";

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
    _renderer->setOrientation(GfxRenderer::LandscapeCounterClockwise);
    // The built-in Noto fonts are DEFLATE-compressed; glyph draws go through
    // FontCacheManager -> FontDecompressor (mirrors crosspoint src/main.cpp:311-315).
    // Without this wiring every glyph returns null and pages render blank.
    static FontDecompressor pocFontDecompressor;
    static FontCacheManager pocFontCacheManager(_renderer->getFontMap(), _renderer->getSdCardFonts());
    if (!pocFontDecompressor.init()) {
      snprintf(_status, sizeof(_status), "font decompressor init failed");
    }
    pocFontCacheManager.setFontDecompressor(&pocFontDecompressor);
    _renderer->setFontCacheManager(&pocFontCacheManager);
    // Reader size ramp: NotoSerif regenerated at 8/9/10pt for this 129-PPI
    // panel (stock crosspoint fonts start at 12pt, baked for ~220-PPI glass).
    // Font id == point size; 'f' cycles through POC_FONT_SIZES.
#define POC_REG_FAMILY(sz)                                                             \
    {                                                                                  \
      static EpdFont reg(&notoserif_##sz##_regular);                                   \
      static EpdFont bold(&notoserif_##sz##_bold);                                     \
      static EpdFont italic(&notoserif_##sz##_italic);                                 \
      static EpdFont boldItalic(&notoserif_##sz##_bolditalic);                         \
      static EpdFontFamily family(&reg, &bold, &italic, &boldItalic);                  \
      _renderer->insertFont(sz, family);                                               \
    }
    POC_REG_FAMILY(8)
    POC_REG_FAMILY(9)
    POC_REG_FAMILY(10)
    POC_REG_FAMILY(12)
#undef POC_REG_FAMILY
    _spec.fontId = POC_FONT_SIZES[_fontIdx];
    _spec.viewportWidth = 240 - 2 * POC_MARGIN;
    _spec.viewportHeight = 320 - 2 * POC_MARGIN - POC_FOOTER_H;
    _spec.hyphenationEnabled = true;
    _spec.embeddedStyle = true;
  }

  bool openBook() {
    File dir = SD.open("/books");
    if (!dir || !dir.isDirectory()) {
      snprintf(_status, sizeof(_status), "no /books folder on SD");
      if (dir) dir.close();
      return false;
    }
    String path;
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      String n = f.name();
      if (!f.isDirectory() && (n.endsWith(".epub") || n.endsWith(".EPUB"))) {
        path = String("/books/") + n;
        f.close();
        break;
      }
      f.close();
    }
    dir.close();
    if (path.isEmpty()) {
      snprintf(_status, sizeof(_status), "no .epub in /books");
      return false;
    }
    Storage.ensureDirectoryExists("/books/.crosspoint");
    _epub = std::make_shared<Epub>(std::string(path.c_str()), std::string("/books/.crosspoint"));
    if (!_epub->load(true)) {
      snprintf(_status, sizeof(_status), "epub load failed: %s", path.c_str());
      _epub.reset();
      return false;
    }
    const int start = _epub->getSpineIndexForTextReference();
    return openSpine(start >= 0 ? start : 0, 0);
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
    }
    _section->currentPage = page;
    return true;
  }

  void blit(GxEPDDisplay& gx) {
    HalDisplay& hal = crosspointHalDisplay();
    const uint8_t* fb = hal.getFrameBuffer();
    if (!fb) return;
    // Engine framebuffer: 1bpp MSB-first, set bit = white (GxEPD2 convention).
    for (int y = 0; y < 320; y++) {
      const uint8_t* row = fb + y * 30;
      for (int xb = 0; xb < 30; xb++) {
        const uint8_t b = row[xb];
        for (int bit = 0; bit < 8; bit++) {
          const bool white = b & (0x80 >> bit);
          gx.drawPixelRaw(xb * 8 + bit, y, white ? GxEPD_WHITE : GxEPD_BLACK);
        }
      }
    }
    hal.clearDirty();
  }

public:
  explicit CrosspointPocScreen(std::function<void()> exitCb) : _exitCb(std::move(exitCb)) {}

  void enter(DisplayDriver& d) {
    (void)d;
    initEngineOnce();
    if (!_ready) _ready = openBook();  // keep in-session position on re-entry
  }

  void poll() override {
    // Advance an in-progress chapter build a little every loop tick. Pure
    // CPU+SD work, no display involvement -- the mesh loop runs between ticks
    // and renders stay on their own (slower) cadence.
    if (_ready && _section && _section->isBuilding() && !_section->isBuildComplete()) {
      _section->buildSomeMore(2);
    }
  }

  int render(DisplayDriver& d) override {
    GxEPDDisplay& gx = static_cast<GxEPDDisplay&>(d);
    if (!_ready || !_section) {
      // Tracked raw text: feeds the frame CRC so endFrame() actually pushes.
      // An all-raw frame otherwise computes CRC 0, which equals the
      // invalidateFrameCRC() sentinel, and the panel never refreshes.
      gx.drawTextRawTracked(4, 20, "Crosspoint PoC:", gx.rawFgColor());
      gx.drawTextRawTracked(4, 34, _status, gx.rawFgColor());
      return 60000;
    }
    if (_section->pageCount > 0 && _section->currentPage >= _section->pageCount) {
      _section->currentPage = _section->pageCount - 1;
    }
    _renderer->clearScreen();
    std::unique_ptr<Page> page = _section->pageCount > 0 ? _section->loadPage(_section->currentPage) : nullptr;
    if (page) {
      page->render(*_renderer, _spec.fontId, POC_MARGIN, POC_MARGIN);
    }
    blit(gx);
    // Footer drawn AFTER the blit with the built-in 5x7 raw font: stays inside
    // the bottom margin (the engine's 12pt line box is ~34px tall and spilled
    // past row 320, spamming per-pixel out-of-range errors).
    char footer[64];
    snprintf(footer, sizeof(footer), "%d/%u  ch %d/%d  %dpt%s", _section->currentPage + 1,
             (unsigned)_section->estimatedTotalPages(), _spine + 1,
             _epub ? _epub->getSpineItemsCount() : 0, POC_FONT_SIZES[_fontIdx],
             _section->isBuildComplete() ? "" : " ...");
    // Tracked: the footer (page number/build progress) is this frame's CRC
    // fingerprint -- endFrame() pushes exactly when it changes. The page blit
    // itself is untracked raw pixels; without a tracked call the frame CRC is
    // 0 == the invalidate sentinel and endFrame() never refreshes the panel.
    gx.drawTextRawTracked(POC_MARGIN, 320 - 10, footer, gx.rawFgColor());
    return _section->isBuildComplete() ? 60000 : 1500;
  }

  bool handleInput(char c) override {
    if (c == KEY_CANCEL || c == 'q') {
      if (_exitCb) _exitCb();
      return true;
    }
    if (!_ready || !_section) return false;
    if (c == KEY_RIGHT || c == KEY_NEXT || c == 'n' || c == ' ') {
      if (_section->currentPage + 1 < _section->pageCount) {
        _section->currentPage++;
      } else if (_section->isBuildComplete()) {
        openSpine(_spine + 1, 0);
      }
      return true;
    }
    if (c == KEY_LEFT || c == KEY_PREV || c == 'p') {
      if (_section->currentPage > 0) {
        _section->currentPage--;
      } else if (_spine > 0) {
        openSpine(_spine - 1, 0);
      }
      return true;
    }
    if (c == 'f') {
      // Cycle reader font size. The section cache is keyed on every spec
      // field, so the size change forces a natural relayout/rebuild.
      _fontIdx = (_fontIdx + 1) % POC_FONT_SIZE_COUNT;
      _spec.fontId = POC_FONT_SIZES[_fontIdx];
      openSpine(_spine, 0);
      return true;
    }
    if (c == 'c') {
      // Debug: discard this book's section/image caches and rebuild from the
      // EPUB (covers caches written by earlier broken sessions).
      if (_epub) {
        const int spine = _spine;
        _section.reset();
        _epub->clearCache();
        _epub->setupCacheDir();
        openSpine(spine, 0);
      }
      return true;
    }
    if (c == ']') {
      openSpine(_spine + 1, 0);
      return true;
    }
    if (c == '[') {
      openSpine(_spine - 1, 0);
      return true;
    }
    return false;
  }
};

#endif  // MECK_CROSSPOINT_POC
