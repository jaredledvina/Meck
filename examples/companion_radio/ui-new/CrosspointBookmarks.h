#pragma once

// =============================================================================
// Per-book bookmark persistence for the Crosspoint reader.
//
// Vendored from crosspoint-reader src/BookmarkEntry.h + src/util/BookmarkFile
// + src/util/BookmarkUtil (MIT, see lib/crosspoint/LICENSE), reduced to a
// single header for Meck's single-TU screen model. MECK-PORT deltas:
//   - bookmarks live under /books/.crosspoint/bookmarks/ (Meck's cache root)
//   - no <Logging.h> (its Serial shim must not leak into app code)
//   - functions are inline (included from UITask.cpp only)
// The JSON schema matches upstream exactly, including the re-pagination-immune
// visible-text offset ("vo").
// =============================================================================

#ifdef MECK_CROSSPOINT_READER

// NOTE: PersistableStore.h is deliberately NOT used here -- it pulls in the
// vendored Logging.h whose `#define Serial ...` shim must not reach app code.
// The small JSON file helpers below go straight through HalFile instead.
#include <ArduinoJson.h>
#include <HalStorage.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

// A single bookmark entry -- a position in a book.
struct BookmarkEntry {
  std::string xpath;    // XPath-like progress string (sync-oriented; unused here)
  std::string summary;  // First few words of a page to help identify it
  float percentage;     // Progress percentage (0.0 to 1.0)

  uint16_t computedSpineIndex = 0;        // Spine index at the time of bookmarking
  uint16_t computedChapterPageCount = 0;  // Total page count of the chapter at the time of bookmarking
  uint16_t computedChapterProgress = 0;   // Number of pages into the chapter at the time of bookmarking

  // Exact visible-codepoint offset of the bookmarked page within its spine.
  // Unlike the page number above it is immune to re-pagination, so it lands on
  // the right page under any font/margin/orientation.
  bool hasVisibleTextOffset = false;
  uint32_t visibleTextOffset = 0;
};

namespace BookmarkUtil {

inline std::string getBookmarksDir() { return "/books/.crosspoint/bookmarks/"; }

inline std::string getBookmarkPath(const std::string& bookPath) {
  // remove leading slash and replace internal slashes to create a flat filename
  std::string bookName = std::string(bookPath).erase(0, 1);
  std::replace(bookName.begin(), bookName.end(), '/', '_');
  std::replace(bookName.begin(), bookName.end(), '\\', '_');
  const size_t lastDot = bookName.find_last_of('.');
  if (lastDot != std::string::npos) {
    bookName.erase(lastDot);
  }
  bookName += ".json";
  return getBookmarksDir() + bookName;
}

inline std::string sanitizeBookmarkSummary(std::string summary) {
  summary.erase(
      std::unique(summary.begin(), summary.end(), [](char a, char b) { return std::isspace(a) && std::isspace(b); }),
      summary.end());
  summary.erase(std::remove(summary.begin(), summary.end(), '\n'), summary.end());
  summary.erase(summary.begin(),
                std::find_if(summary.begin(), summary.end(), [](unsigned char ch) { return !std::isspace(ch); }));
  summary.erase(
      std::find_if(summary.rbegin(), summary.rend(), [](unsigned char ch) { return !std::isspace(ch); }).base(),
      summary.end());
  if (summary.size() > 72) {
    summary.resize(72);
  }
  return summary;
}

}  // namespace BookmarkUtil

namespace BookmarkFile {

inline bool readDocFromFile(const char* path, JsonDocument& doc) {
  if (!Storage.exists(path)) return false;
  HalFile f;
  if (!Storage.openFileForRead("BKM", path, f)) return false;
  std::string raw;
  raw.resize(f.size());
  const int got = f.read(raw.data(), raw.size());
  f.close();
  if (got <= 0) return false;
  raw.resize((size_t)got);
  return deserializeJson(doc, raw) == DeserializationError::Ok;
}

inline bool writeDocToFile(const char* path, const JsonDocument& doc) {
  std::string out;
  serializeJson(doc, out);
  HalFile f;
  if (!Storage.openFileForWrite("BKM", path, f)) return false;
  const bool ok = f.write(out.data(), out.size()) == out.size();
  f.close();
  return ok;
}

// Loads the bookmarks for bookPath. The vector is cleared first; a missing or
// empty bookmark file yields an empty list and returns false.
inline bool load(const std::string& bookPath, std::vector<BookmarkEntry>& bookmarks) {
  bookmarks.clear();
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  JsonDocument doc;
  if (!readDocFromFile(path.c_str(), doc)) {
    return false;
  }
  JsonArray arr = doc["bookmarks"].as<JsonArray>();
  bookmarks.reserve(arr.size());
  for (JsonObject obj : arr) {
    bookmarks.emplace_back();
    auto& bookmark = bookmarks.back();
    bookmark.xpath = obj["xpath"] | "";
    bookmark.percentage = obj["percentage"] | static_cast<float>(0);
    bookmark.summary = obj["summary"] | "";
    bookmark.computedSpineIndex = obj["si"] | static_cast<uint16_t>(0);
    bookmark.computedChapterPageCount = obj["pc"] | static_cast<uint16_t>(0);
    bookmark.computedChapterProgress = obj["pp"] | static_cast<uint16_t>(0);
    if (!obj["vo"].isNull()) {
      bookmark.visibleTextOffset = obj["vo"] | static_cast<uint32_t>(0);
      bookmark.hasVisibleTextOffset = true;
    }
  }
  return true;
}

// Saves the bookmarks for bookPath, creating the bookmarks directory as needed.
inline bool save(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks) {
  JsonDocument doc;
  JsonArray arr = doc["bookmarks"].to<JsonArray>();
  for (const auto& bookmark : bookmarks) {
    JsonObject obj = arr.add<JsonObject>();
    obj["xpath"] = bookmark.xpath;
    obj["percentage"] = bookmark.percentage;
    obj["summary"] = bookmark.summary;
    obj["si"] = bookmark.computedSpineIndex;
    obj["pc"] = bookmark.computedChapterPageCount;
    obj["pp"] = bookmark.computedChapterProgress;
    if (bookmark.hasVisibleTextOffset) {
      obj["vo"] = bookmark.visibleTextOffset;
    }
  }
  Storage.mkdir(BookmarkUtil::getBookmarksDir().c_str());
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  return writeDocToFile(path.c_str(), doc);
}

}  // namespace BookmarkFile

#endif  // MECK_CROSSPOINT_READER
