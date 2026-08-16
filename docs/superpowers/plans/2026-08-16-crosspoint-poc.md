# Crosspoint Reader PoC Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Render a real EPUB (native layout, CSS, hyphenation, TOC-capable engine) on the T-Deck Pro's 240×320 e-ink inside Meck firmware, with page turns and chapter navigation, using the vendored crosspoint-reader engine — proving toolchain, display shim, storage shim, and SPI coexistence.

**Architecture:** Vendor crosspoint's engine libraries (`lib/Epub`, `lib/GfxRenderer`, `lib/EpdFont`, support libs) unmodified except two C++20→C++17 backports, under `lib/crosspoint/`. Replace crosspoint's `lib/hal` with a Meck-native shim: `HalDisplay` owns a 9,600-byte 1-bpp framebuffer blitted into Meck's GxEPD2 pipeline via the existing raw-pixel path; `HalStorage`/`HalFile` reimplemented over Arduino `SD.h` `fs::File`. A new `CrosspointPocScreen` (Meck `UIScreen`) drives Epub→Section→Page cooperatively from UITask's loop — no new FreeRTOS tasks, no crosspoint main loop, no network stack.

**Tech Stack:** PlatformIO `espressif32@6.11.0` (Arduino core 2.x, GCC 8.4), `-std=gnu++17`, GxEPD2 1.5.9, SD.h, crosspoint engine @ `b3d1e79d0414386d505edea4d5e1399244092341`.

**Spec:** Feasibility report (artifact "Crosspoint on the T-Deck Pro", 2026-08-16) + agent research in `/private/tmp/claude-501/-Users-ghavil-Projects-Meck/fcde92dc-b3d9-4614-af27-ad78d18a980d/scratchpad/results/`. Crosspoint source clone: `/private/tmp/claude-501/-Users-ghavil-Projects-Meck/fcde92dc-b3d9-4614-af27-ad78d18a980d/scratchpad/crosspoint-reader` (referred to as `$XPT` below).

## Global Constraints

- Worktree: `/Users/ghavil/Projects/Meck/.claude/worktrees/crosspoint-reader-poc`, branch `worktree-crosspoint-reader-poc`. All commands run from the worktree root.
- Build platform stays `platformio/espressif32@6.11.0`. Never bump the platform.
- The only build target for this PoC: `pio run -e meck_audio_standalone`. **There is no host test rig in Meck — a clean compile of this env IS the per-task test gate** (a deliberate deviation from strict TDD; on-device validation is Task 5). Baseline: Flash 39.7% (2,603,633 / 6,553,600 B), RAM 24.6%.
- Commit style (user's global git rules — these override any tool default): subject only, `[subsystem] short imperative purpose`, e.g. `[reader] vendor crosspoint engine libraries`. **No body, no Co-Authored-By, no AI/Claude references of any kind.** Use subsystem `[reader]` for all commits in this plan.
- Every modification inside a vendored file gets a `// MECK-PORT:` comment on the changed line(s). Vendored files are otherwise byte-identical to upstream.
- **Never declare `extern HalDisplay display;` anywhere.** Meck defines a global `display` of type `GxEPDDisplay` (`variants/lilygo_tdeck_pro/target.cpp:30`); C++ global-variable symbols are not type-mangled, so a mismatched extern would silently bind to it and corrupt memory.
- All Meck-side source edits are guarded by `#ifdef MECK_CROSSPOINT_POC` (define added to the `meck_audio_standalone` env in Task 3) except the `SD.begin` max_files bump, which is unconditional but harmless.
- Do not vendor: `$XPT/lib/hal` (replaced by shim), `$XPT/lib/KOReaderSync` (wolfSSL/GPL), `$XPT/lib/Xtc` (hardcoded 480×800), `$XPT/lib/OpdsParser`, `$XPT/lib/JsonParser` (network-only — but see Task 1 note if the compile demands JsonParser), anything from `$XPT/src/` or `$XPT/freeink-sdk/`.
- After every `pio run`, record the Flash/RAM percentages in the commit-gate step. Abort and reassess if Flash exceeds 85%.

---

### Task 1: Vendor the engine libraries

**Files:**
- Create: `lib/crosspoint/` (vendored subtree, see copy list)
- Create: `lib/crosspoint/LICENSE` (crosspoint's MIT text, verbatim)
- Create: `lib/crosspoint/VENDORED.md`
- Modify: `variants/lilygo_tdeck_pro/platformio.ini` (the `[LilyGo_TDeck_Pro]` base section, after `lib_deps`)

**Interfaces:**
- Produces: engine headers reachable as `#include <Epub.h>`, `#include "Epub/Section.h"`, `#include <GfxRenderer.h>`, `#include <EpdFontFamily.h>` etc. for later tasks. Libraries are inert until something includes them (PlatformIO LDF chain mode), so this task cannot break the build.

- [ ] **Step 1: Copy the libraries**

```bash
XPT=/private/tmp/claude-501/-Users-ghavil-Projects-Meck/fcde92dc-b3d9-4614-af27-ad78d18a980d/scratchpad/crosspoint-reader
mkdir -p lib/crosspoint
for d in Epub GfxRenderer EpdFont Txt ZipFile InflateReader miniz uzlib expat MiniBidi Utf8 XmlParserUtils FsHelpers Memory Logging Serialization JpegToBmpConverter PngToBmpConverter; do
  cp -R "$XPT/lib/$d" lib/crosspoint/
done
cp "$XPT/LICENSE" lib/crosspoint/LICENSE
```

Note: `lib/miniz` MUST be copied intact including `src/MinizConfig.h` — it renames `tinfl_*` symbols to dodge the ESP32-S3 ROM linker's fixed-address `tinfl_*` bindings (silent inflate corruption otherwise). Never "simplify" it to stock miniz.

- [ ] **Step 2: Write `lib/crosspoint/VENDORED.md`**

```markdown
# Vendored: CrossPoint Reader engine

Source: https://github.com/crosspoint-reader/crosspoint-reader
Commit: b3d1e79d0414386d505edea4d5e1399244092341 (develop, 2026-08-16)
License: MIT (see LICENSE in this directory). Sub-libraries carry their own
notices: expat (MIT), miniz (MIT), uzlib (zlib), MiniBidi (MIT, mintty-derived).
Fonts under EpdFont/builtinFonts are Noto Sans/Serif bitmap conversions (SIL OFL 1.1).

Not vendored: lib/hal (replaced by MeckHal shim), KOReaderSync / network stack
(GPL-3.0 wolfSSL dependency), Xtc (fixed 480x800), freeink-sdk, src/.

Local modifications are marked with `// MECK-PORT:` comments:
- Memory/Memory.h — C++20 requires-clauses -> enable_if (GCC 8.4)
- Epub/Epub/css/CssParser.cpp — std::from_chars<float> -> strtof (GCC 8.4)
- GfxRenderer/GfxRenderer.cpp — BoardConfig/HalGPIO includes -> MeckHal stubs
```

- [ ] **Step 3: Register the library folder for T-Deck envs only**

In `variants/lilygo_tdeck_pro/platformio.ini`, inside the `[LilyGo_TDeck_Pro]` section (it currently has `build_flags`, `build_src_filter`, `lib_deps` — append after `lib_deps`):

```ini
lib_extra_dirs = lib/crosspoint
```

- [ ] **Step 4: Verify the build is untouched**

Run: `pio run -e meck_audio_standalone`
Expected: SUCCESS with Flash ≈ 39.7% unchanged (nothing includes the engine yet, so LDF compiles none of it).

- [ ] **Step 5: Commit**

```bash
git add lib/crosspoint variants/lilygo_tdeck_pro/platformio.ini
git commit -m "[reader] vendor crosspoint engine libraries"
```

---

### Task 2: C++17 toolchain bump and the two C++20 backports

**Files:**
- Modify: `variants/lilygo_tdeck_pro/platformio.ini` (`[LilyGo_TDeck_Pro]` section)
- Modify: `lib/crosspoint/Memory/Memory.h:23-34`
- Modify: `lib/crosspoint/Epub/Epub/css/CssParser.cpp` (`tryParseNumber`, ~line 107)

**Interfaces:**
- Produces: whole Meck T-Deck build compiles under `-std=gnu++17`; `makeUniqueNoThrow<T>()` / `makeUniqueNoThrow<T[]>(n)` keep their exact signatures for engine callers.

- [ ] **Step 1: Bump the standard for all T-Deck Pro envs**

In `[LilyGo_TDeck_Pro]` add to the existing `build_flags` list (top, near `-I variants/lilygo_tdeck_pro`):

```ini
  -std=gnu++17
```

and add a new key to the same section:

```ini
build_unflags = -std=gnu++11
```

Also append these engine-support flags to the same `build_flags` (they are inert until the engine compiles, but belong with the toolchain change):

```ini
  -D PNG_MAX_BUFFERED_PIXELS=16416
  -D ENABLE_SERIAL_LOG
  -D LOG_LEVEL=1
```

- [ ] **Step 2: Backport `Memory.h` requires-clauses**

Replace lines 23-34 of `lib/crosspoint/Memory/Memory.h`:

```cpp
// MECK-PORT: C++20 requires-clauses / std::is_unbounded_array_v replaced with
// C++17 enable_if for GCC 8.4 (Arduino core 2.x). Signatures unchanged.
template <typename T, typename... Args, typename std::enable_if<!std::is_array<T>::value, int>::type = 0>
std::unique_ptr<T> makeUniqueNoThrow(Args&&... args) {
  return std::unique_ptr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
}

template <typename T, typename std::enable_if<std::is_array<T>::value && std::extent<T>::value == 0, int>::type = 0>
std::unique_ptr<T> makeUniqueNoThrow(size_t count) {
  using Elem = std::remove_extent_t<T>;
  return std::unique_ptr<T>(new (std::nothrow) Elem[count]());
}
```

- [ ] **Step 3: Backport `CssParser.cpp` float from_chars**

In `lib/crosspoint/Epub/Epub/css/CssParser.cpp`, the template `tryParseNumber` (~line 107) calls `std::from_chars(begin, end, out)` — libstdc++ 8 has no float overload. Replace the function body:

```cpp
template <typename T>
bool tryParseNumber(std::string_view s, T& out) {
  const char* begin = s.data();
  const char* end = s.data() + s.size();
  if (begin < end && *begin == '+') ++begin;
  // MECK-PORT: GCC 8.4 has integral-only std::from_chars; parse floats via strtof
  // on a bounded copy (CSS tokens are short), keep from_chars for integrals.
  if constexpr (std::is_floating_point_v<T>) {
    char buf[32];
    const size_t n = static_cast<size_t>(end - begin);
    if (n == 0 || n >= sizeof(buf)) return false;
    memcpy(buf, begin, n);
    buf[n] = '\0';
    char* endp = nullptr;
    const float v = strtof(buf, &endp);
    if (endp != buf + n) return false;
    out = static_cast<T>(v);
    return true;
  } else {
    const auto r = std::from_chars(begin, end, out);
    return r.ec == std::errc{} && r.ptr == end;
  }
}
```

Add `#include <cstring>` to the file's include block if not already present.

- [ ] **Step 4: Verify Meck builds under C++17**

Run: `pio run -e meck_audio_standalone`
Expected: SUCCESS (this proves MeshCore + RadioLib + GxEPD2 + audio libs under gnu++17; engine still not compiled). If a dependency fails on gnu++17, fix forward only if trivial (missing include); otherwise stop and report — this would be new information contradicting the research.

- [ ] **Step 5: Commit**

```bash
git add variants/lilygo_tdeck_pro/platformio.ini lib/crosspoint/Memory/Memory.h lib/crosspoint/Epub/Epub/css/CssParser.cpp
git commit -m "[reader] build tdeck envs as gnu++17 with c++17 engine backports"
```

---

### Task 3: MeckHal shim + engine compile gate

This is the pivotal task: after it, the entire crosspoint engine compiles and links inside Meck firmware.

**Files:**
- Create: `lib/crosspoint/MeckHal/BoardConfig.h`
- Create: `lib/crosspoint/MeckHal/HalGPIO.h`
- Create: `lib/crosspoint/MeckHal/HalDisplay.h`
- Create: `lib/crosspoint/MeckHal/HalDisplay.cpp`
- Create: `lib/crosspoint/MeckHal/HalStorage.h`
- Create: `lib/crosspoint/MeckHal/HalStorage.cpp`
- Create: `examples/companion_radio/ui-new/CrosspointSmoke.cpp` (temporary — deleted in Task 4)
- Modify: `variants/lilygo_tdeck_pro/platformio.ini` (`[env:meck_audio_standalone]` build_flags: add `-D MECK_CROSSPOINT_POC`)

**Interfaces:**
- Consumes: engine headers from Task 1; `EINK_WIDTH`/`EINK_HEIGHT` (=240/320) build defines; Meck's mounted SD card (`SD` global from `<SD.h>`).
- Produces (Task 4 relies on these exact names):
  - `class HalDisplay` with the full crosspoint public API (see `$XPT/lib/hal/HalDisplay.h`) minus `extern HalDisplay display`; singleton spelled `HalDisplay& crosspointHalDisplay()`.
  - `class HalStorage` / `class HalFile` with crosspoint's exact public API (`$XPT/lib/hal/HalStorage.h`), `Storage` macro included.
  - `oflag_t` typedef and `O_AT_END` constant available via `HalStorage.h`.

- [ ] **Step 1: Write `BoardConfig.h` stub**

```cpp
#pragma once
#include <cstdint>
// MECK-PORT: minimal stand-in for freeink-sdk BoardConfig. The engine's only
// use is GfxRenderer::getOrientedViewableTRBL() reading bezel insets
// (GfxRenderer.cpp:2261). The T-Deck Pro panel is fully viewable: all zero.
struct BoardConfig {
  struct ViewableInsets {
    int16_t top = 0, right = 0, bottom = 0, left = 0;
  };
  struct Profile {
    ViewableInsets viewableInsets{};
  };
  static inline const Profile ACTIVE{};
};
```

If the compiler reports other `BoardConfig::` members used by vendored code, add equally-inert fields here — do not patch the vendored file for BoardConfig.

- [ ] **Step 2: Write `HalGPIO.h` stub**

```cpp
#pragma once
// MECK-PORT: GfxRenderer.cpp includes <HalGPIO.h> but references no symbol from
// it (verified by grep). Input on Meck goes through UIScreen::handleInput.
```

- [ ] **Step 3: Write the `HalDisplay` shim**

`HalDisplay.h` — reproduce crosspoint's class surface exactly (copy the declaration from `$XPT/lib/hal/HalDisplay.h`), with these deltas:
- Remove `#include <EInkDisplay.h>` and the `EInkDisplay einkDisplay;` member; the shim owns `uint8_t* frameBuffer_ = nullptr;` and `bool inverted_ = false; bool dirty_ = false;` instead.
- Dimensions: `static constexpr uint16_t DISPLAY_WIDTH = EINK_WIDTH;` (=240), `DISPLAY_HEIGHT = EINK_HEIGHT;` (=320), `DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;` (=30), `BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;` (=9600).
- **Do NOT declare `extern HalDisplay display;`** (see Global Constraints). Instead declare `HalDisplay& crosspointHalDisplay();`
- Add `bool isDirty() const { return dirty_; } void clearDirty() { dirty_ = false; }` (the PoC screen's deferred-push handshake).

`HalDisplay.cpp` — semantics (framebuffer format: 1 bpp, MSB-first, row-major, **set bit = white**, same as GxEPD2):

```cpp
#include "HalDisplay.h"
#include <cstring>
#include <cstdlib>

HalDisplay& crosspointHalDisplay() {
  static HalDisplay instance;
  return instance;
}

HalDisplay::HalDisplay() {}
HalDisplay::~HalDisplay() {}

void HalDisplay::begin(bool) {
  if (!frameBuffer_) frameBuffer_ = static_cast<uint8_t*>(malloc(BUFFER_SIZE));
  clearScreen(0xFF);
}
void HalDisplay::clearScreen(uint8_t color) const {
  if (frameBuffer_) memset(frameBuffer_, color, BUFFER_SIZE);
}
uint8_t* HalDisplay::getFrameBuffer() const { return frameBuffer_; }
uint16_t HalDisplay::getDisplayWidth() const { return DISPLAY_WIDTH; }
uint16_t HalDisplay::getDisplayHeight() const { return DISPLAY_HEIGHT; }
uint16_t HalDisplay::getDisplayWidthBytes() const { return DISPLAY_WIDTH_BYTES; }
uint32_t HalDisplay::getBufferSize() const { return BUFFER_SIZE; }

// Deferred-push model: the engine "displays" by marking the buffer dirty; the
// PoC screen blits it into Meck's GxEPD2 frame during UIScreen::render(), so
// UITask keeps owning the panel (toasts still composite over book pages).
void HalDisplay::displayBuffer(RefreshMode, bool) { dirty_ = true; }
void HalDisplay::displayBufferAsync(RefreshMode) { dirty_ = true; }
void HalDisplay::refreshDisplay(RefreshMode, bool) { dirty_ = true; }
void HalDisplay::waitRefreshComplete() {}
bool HalDisplay::supportsAsyncRefresh() const { return false; }

void HalDisplay::setInverted(bool inverted) { inverted_ = inverted; }
bool HalDisplay::toggleInverted() { inverted_ = !inverted_; return inverted_; }
bool HalDisplay::isInverted() const { return inverted_; }
void HalDisplay::deepSleep() {}
void HalDisplay::setBusyWaitSliceHook(bool (*)(int8_t, uint8_t)) {}

// Framebuffer loan: refuse it. buildscratch::claim() has a heap fallback when
// no loan is active, and 8MB PSRAM makes the loan pointless on this hardware.
uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t*) { return nullptr; }
void HalDisplay::returnFrameBufferStorage() {}

// Mono panel: every grayscale entry point is a no-op and every capability
// predicate answers false; the engine's BW fallback paths handle the rest.
void HalDisplay::preconditionGrayscale() {}
void HalDisplay::preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}
void HalDisplay::displayGrayscaleBase(RefreshMode, bool) { dirty_ = true; }
void HalDisplay::copyGrayscaleBuffers(const uint8_t*, const uint8_t*) {}
void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t*) {}
void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t*) {}
void HalDisplay::cleanupGrayscaleBuffers(const uint8_t*) {}
void HalDisplay::displayGrayBuffer(bool) { dirty_ = true; }
void HalDisplay::writeGrayscalePlaneStrip(bool, const uint8_t*, uint16_t, uint16_t) {}
bool HalDisplay::supportsStripGrayscale() const { return false; }
bool HalDisplay::combinesGrayscaleBase() const { return false; }
```

`drawImage`/`drawImageTransparent`: implement as MSB-first 1-bpp blits into `frameBuffer_` at (x,y) — copy the pixel loop semantics from `$XPT/lib/hal/HalDisplay.cpp` (154 lines; read it first and mirror its behavior minus the `einkDisplay` calls).

- [ ] **Step 4: Write the `HalStorage`/`HalFile` shim**

`HalStorage.h`: copy crosspoint's declaration verbatim (`$XPT/lib/hal/HalStorage.h`) with one delta — replace `#include <common/FsApiConstants.h>` with:

```cpp
// MECK-PORT: SdFat's oflag_t replaced with a POSIX-flag typedef over SD.h.
#include <fcntl.h>
typedef int oflag_t;
#ifndef O_AT_END
#define O_AT_END 0x4000  // SdFat extension: seek to end after open
#endif
```

`HalStorage.cpp`: implement over Arduino `SD.h` (`#include <SD.h>`, `#include <FS.h>`). Key implementation decisions:

```cpp
// HalFile::Impl is a thin wrapper:
class HalFile::Impl {
 public:
  fs::File f;
};

// Flag mapping in HalStorage::open(path, oflag):
//   O_RDONLY (0)                    -> FILE_READ  ("r")
//   O_WRONLY with O_CREAT|O_TRUNC   -> "w"
//   O_WRONLY with O_APPEND          -> "a"
//   O_RDWR   with O_CREAT           -> try "r+"; if that fails (missing file), "w+"
//   O_RDWR   without O_CREAT        -> "r+"
//   then: if (oflag & O_AT_END) f.seek(f.size());
// (The engine's only non-default usage is O_RDWR — 4 call sites; grep
//  `grep -rn "O_RDWR" lib/crosspoint/` during implementation to confirm the
//  exact combos and cover each.)
```

- `HalStorage::begin()`: the card is already mounted by Meck's `main.cpp` (`SD.begin(...)` at boot); just verify `SD.cardType() != CARD_NONE`, create the recursive `storageMutex`, set `initialized = true`.
- Every public method takes the mutex (match crosspoint's `StorageLock` pattern — a small RAII struct around `xSemaphoreTakeRecursive`/`GiveRecursive`).
- `HalFile` methods map 1:1 onto `fs::File`: `size/fileSize/fileSize64 -> f.size()`, `seek(pos) -> f.seek(pos)`, `seekCur(off) -> f.seek(off, SeekCur)`, `seekSet -> f.seek(pos, SeekSet)`, `position -> f.position()`, `available -> f.available()`, `read(buf,n) -> f.read((uint8_t*)buf,n)`, `write -> f.write`, `flush -> f.flush()`, `close -> f.close(); return true;`, `isDirectory -> f.isDirectory()`, `openNextFile -> wrap f.openNextFile()`, `rewindDirectory -> f.rewindDirectory()`, `isOpen`/`operator bool` -> `(bool)f`, `getName` -> `f.name()` (core 2.x returns the basename — that matches SdFat `getName` semantics).
- `HalFile::rename(newPath)`: fs::File has no rename; store the open path in Impl and delegate to `SD.rename` after closing, or leave as `return false;` with a `// MECK-PORT:` note if nothing in the engine calls it (`grep -rn "\.rename(" lib/crosspoint/` to confirm).
- `HalStorage::listFiles/readFile/readFileToStream/readFileToBuffer/writeFile/ensureDirectoryExists/mkdir/exists/remove/rename/rmdir/removeDir/openFileForRead/openFileForWrite`: straightforward compositions of the above; mirror the return-value semantics documented in the header comments.
- Define the static: `HalStorage HalStorage::instance;`

- [ ] **Step 5: Patch GfxRenderer's two include sites**

In `lib/crosspoint/GfxRenderer/GfxRenderer.cpp` lines 4 and 7, the includes `<BoardConfig.h>` and `<HalGPIO.h>` now resolve to the MeckHal stubs automatically (LDF). No edit needed — verify by building. If the LDF picks nothing for them, add `MeckHal` to the smoke TU's includes instead. Only if resolution fails, change the two includes to relative stub paths with `// MECK-PORT:` comments.

- [ ] **Step 6: Write the compile-gate smoke TU**

`examples/companion_radio/ui-new/CrosspointSmoke.cpp`:

```cpp
// MECK-PORT: temporary compile gate for the vendored crosspoint engine.
// Forces the LDF to build and link the whole engine inside Meck firmware.
// Replaced by CrosspointPocScreen in the next commit.
#ifdef MECK_CROSSPOINT_POC
#include <Epub.h>
#include <Epub/Section.h>
#include <Epub/ReaderRenderSpec.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <memory>

void crosspointEngineSmoke() {  // never called; exists to force linkage
  HalDisplay& hal = crosspointHalDisplay();
  hal.begin();
  static GfxRenderer renderer(hal);
  renderer.begin();
  renderer.setOrientation(GfxRenderer::LandscapeCounterClockwise);
  auto epub = std::make_shared<Epub>(std::string("/books/x.epub"), std::string("/books/.crosspoint"));
  epub->load(true);
  Section section(epub, 0, renderer);
  ReaderRenderSpec spec;
  spec.viewportWidth = 224;
  spec.viewportHeight = 300;
  section.startBuild(spec);
  section.buildSomeMore(1);
  auto page = section.loadPage(0);
  if (page) page->render(renderer, 0, 8, 8);
}
#endif
```

(If `Page` needs its own include, add `#include <Epub/Page.h>`.)

- [ ] **Step 7: Add the PoC define**

In `[env:meck_audio_standalone]` build_flags add:

```ini
  -D MECK_CROSSPOINT_POC
```

- [ ] **Step 8: Build until green — the expected-failure loop**

Run: `pio run -e meck_audio_standalone 2>&1 | tail -40`

This step WILL iterate. Expected classes of error, in rough order, and the sanctioned fix for each:
1. Missing include resolution (`Epub/...` vs `<...>` paths): adjust the smoke TU's include forms, not the vendored files.
2. Engine file referencing a hal symbol the shim lacks (e.g. a global, a HalFrontlight): add the minimal stub to MeckHal, `// MECK-PORT:` documented.
3. Engine file referencing crosspoint app globals (`SETTINGS`, `APP_STATE`) — research says lib/ is clean of these; if one appears, stop and report rather than stubbing app state.
4. GCC 8.4 C++17 gaps beyond the two known patches: fix with minimal `// MECK-PORT:` edits, and record each in VENDORED.md.
5. `PNGdec`/`JPEGDEC` API drift: both are already in the env's lib_deps (`bitbank2/PNGdec@^1.0.1` resolves to 1.1.x; `bitbank2/JPEGDEC` unpinned). If JPEGDEC master has drifted from crosspoint's pinned `8628297`, pin the Meck lib_dep to that commit: `https://github.com/bitbank2/JPEGDEC.git#8628297`.

Expected end state: SUCCESS. Record Flash% (expect roughly 55–70% — engine + all 10 hyphenation tries + any linked fonts).

- [ ] **Step 9: Commit**

```bash
git add lib/crosspoint/MeckHal examples/companion_radio/ui-new/CrosspointSmoke.cpp variants/lilygo_tdeck_pro/platformio.ini lib/crosspoint/VENDORED.md
git commit -m "[reader] add meck hal shim and compile crosspoint engine into firmware"
```

---

### Task 4: The PoC reader screen

**Files:**
- Create: `examples/companion_radio/ui-new/CrosspointPocScreen.h`
- Delete: `examples/companion_radio/ui-new/CrosspointSmoke.cpp`
- Modify: `examples/companion_radio/ui-new/UITask.h` (screen pointer + goto method, `#ifdef MECK_CROSSPOINT_POC`)
- Modify: `examples/companion_radio/ui-new/UITask.cpp` (construct screen in `begin()` near the other constructions ~line 1566-1606; short-circuit `gotoTextReader()` ~line 3133)
- Modify: `examples/companion_radio/main.cpp:2237` (`SD.begin` max_files)

**Interfaces:**
- Consumes: `HalDisplay& crosspointHalDisplay()`, `Storage` macro, engine API exactly as in the smoke TU; `GxEPDDisplay::drawPixelRaw/invalidateFrameCRC/rawWidth/rawHeight` (`src/helpers/ui/GxEPDDisplay.h:127-160`); `UIScreen` contract (`src/helpers/ui/UIScreen.h`: `render(DisplayDriver&) -> ms-to-next-render`, `handleInput(char)`, `poll()`; key codes `KEY_LEFT 0xB4`, `KEY_RIGHT 0xB7`, `KEY_CANCEL 27`, `KEY_NEXT 0xF1`, `KEY_PREV 0xF2`).
- Produces: `class CrosspointPocScreen : public UIScreen` with `void enter(GxEPDDisplay& d)`; `UITask::gotoCrosspointPoc()`.

- [ ] **Step 1: SD open-file limit**

`main.cpp:2237` currently: `SD.begin(SDCARD_CS, displaySpi, 4000000)` (with retry loop). Change each call site in that retry block to:

```cpp
SD.begin(SDCARD_CS, displaySpi, 4000000, "/sd", 10)  // MECK-PORT: chapter parse needs 6 concurrent files; ESP32 default max_files=5
```

- [ ] **Step 2: Font registration decision**

The engine draws with fonts registered by the app. Register ONE reader family for the PoC — NotoSerif 12 (smallest serif with all 4 styles):

```bash
grep -n "notoserif_12" lib/crosspoint/EpdFont/builtinFonts/all.h
```

This shows the individual header names and the extern symbols (pattern from crosspoint `src/main.cpp:75`: `EpdFontFamily notoserif12FontFamily(&notoserif12RegularFont, &notoserif12BoldFont, &notoserif12ItalicFont, &notoserif12BoldItalicFont);`). Include ONLY those four headers in the PoC screen — never `builtinFonts/all.h` (that would link ~2.4 MB of fonts).

- [ ] **Step 3: Write `CrosspointPocScreen.h`**

Header-only, matching the ui-new house style. Full skeleton (the implementer fills only mechanical gaps, e.g. exact font header names from Step 2):

```cpp
#pragma once
#ifdef MECK_CROSSPOINT_POC
#include <Epub.h>
#include <Epub/Section.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/Page.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <SD.h>
#include <memory>
#include "../../../src/helpers/ui/UIScreen.h"
#include "../../../src/helpers/ui/GxEPDDisplay.h"
// four notoserif_12 style headers here (Step 2)

#define POC_FONT_ID   1   // any nonzero id; we register it ourselves
#define POC_MARGIN    8
#define POC_FOOTER_H  14

class CrosspointPocScreen : public UIScreen {
  GfxRenderer* _renderer = nullptr;
  std::shared_ptr<Epub> _epub;
  std::unique_ptr<Section> _section;
  ReaderRenderSpec _spec;
  int _spine = 0;
  char _status[96] = "not initialized";
  bool _ready = false;

  void initEngineOnce() {
    if (_renderer) return;
    HalDisplay& hal = crosspointHalDisplay();
    hal.begin();
    _renderer = new GfxRenderer(hal);
    _renderer->begin();
    // GDEQ031T10 is native-portrait; LandscapeCounterClockwise is the
    // identity transform => logical 240x320 portrait. (The enum names assume
    // native-landscape Xteink panels.)
    _renderer->setOrientation(GfxRenderer::LandscapeCounterClockwise);
    // Symbol names per crosspoint src/main.cpp:75; header names from Step 2's grep.
    static EpdFontFamily family(&notoserif12RegularFont, &notoserif12BoldFont,
                                &notoserif12ItalicFont, &notoserif12BoldItalicFont);
    _renderer->insertFont(POC_FONT_ID, family);
    _spec.fontId = POC_FONT_ID;
    _spec.viewportWidth  = 240 - 2 * POC_MARGIN;
    _spec.viewportHeight = 320 - 2 * POC_MARGIN - POC_FOOTER_H;
    _spec.hyphenationEnabled = true;
    _spec.embeddedStyle = true;
  }

  bool openBook() {
    // First .epub directly under /books (Meck's existing book folder).
    File dir = SD.open("/books");
    if (!dir) { snprintf(_status, sizeof(_status), "no /books"); return false; }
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
    if (path.isEmpty()) { snprintf(_status, sizeof(_status), "no .epub in /books"); return false; }
    Storage.ensureDirectoryExists("/books/.crosspoint");
    _epub = std::make_shared<Epub>(std::string(path.c_str()), std::string("/books/.crosspoint"));
    if (!_epub->load(true)) { snprintf(_status, sizeof(_status), "epub load failed"); return false; }
    int start = _epub->getSpineIndexForTextReference();
    _spine = start >= 0 ? start : 0;
    return openSpine(_spine, 0);
  }

  bool openSpine(int idx, int page) {
    if (idx < 0 || idx >= _epub->getSpineItemsCount()) return false;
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

public:
  void enter(GxEPDDisplay& d) {
    (void)d;
    initEngineOnce();
    _ready = openBook();
  }

  bool isActive() const { return _ready; }

  int render(DisplayDriver& d) override {
    auto& gx = static_cast<GxEPDDisplay&>(d);
    HalDisplay& hal = crosspointHalDisplay();
    if (!_ready || !_section) {
      // engine failed: report via raw text so the failure is visible on-device
      gx.drawTextRaw(4, 20, "Crosspoint PoC:", gx.rawFgColor());
      gx.drawTextRaw(4, 34, _status, gx.rawFgColor());
      gx.invalidateFrameCRC();
      return 60000;
    }
    // advance an in-progress chapter build a little each render tick
    if (_section->isBuilding() && !_section->isBuildComplete()) _section->buildSomeMore(2);
    if (_section->currentPage >= _section->pageCount && _section->pageCount > 0)
      _section->currentPage = _section->pageCount - 1;
    _renderer->clearScreen();
    auto page = _section->pageCount > 0 ? _section->loadPage(_section->currentPage) : nullptr;
    if (page) page->render(*_renderer, POC_FONT_ID, POC_MARGIN, POC_MARGIN);
    // footer: "p current/total  spine s/n" via engine text so it exercises drawText
    char footer[64];
    snprintf(footer, sizeof(footer), "%d/%u  ch %d/%d%s", _section->currentPage + 1,
             (unsigned)_section->estimatedTotalPages(), _spine + 1, _epub->getSpineItemsCount(),
             _section->isBuildComplete() ? "" : " ...");
    _renderer->drawText(POC_FONT_ID, POC_MARGIN, 320 - POC_FOOTER_H, footer, true);
    blit(gx, hal);
    return _section->isBuildComplete() ? 60000 : 300;
  }

  bool handleInput(char c) override {
    if (!_ready || !_section) return false;
    if (c == KEY_RIGHT || c == KEY_NEXT || c == 'n' || c == ' ') {
      if (_section->currentPage + 1 < _section->pageCount) _section->currentPage++;
      else if (_section->isBuildComplete()) openSpine(_spine + 1, 0);
      return true;
    }
    if (c == KEY_LEFT || c == KEY_PREV || c == 'p') {
      if (_section->currentPage > 0) _section->currentPage--;
      else if (_spine > 0) openSpine(_spine - 1, 0);
      return true;
    }
    if (c == ']') { openSpine(_spine + 1, 0); return true; }
    if (c == '[') { openSpine(_spine - 1, 0); return true; }
    return false;  // KEY_CANCEL etc. fall through to UITask back-navigation
  }

private:
  void blit(GxEPDDisplay& gx, HalDisplay& hal) {
    const uint8_t* fb = hal.getFrameBuffer();
    if (!fb) return;
    // 1bpp MSB-first, set bit = white — same convention as GxEPD2.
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
    gx.invalidateFrameCRC();
    hal.clearDirty();
  }
};
#endif  // MECK_CROSSPOINT_POC
```

- [ ] **Step 4: Wire into UITask**

`UITask.h` (near the other screen pointers, ~line 88): add

```cpp
#ifdef MECK_CROSSPOINT_POC
  CrosspointPocScreen* crosspoint_poc = nullptr;
#endif
```

plus a `void gotoCrosspointPoc();` declaration near the other goto methods, and the include of `CrosspointPocScreen.h` next to the TextReaderScreen include (match existing include style; it is guarded internally).

`UITask.cpp`:
- In `begin()` where screens are constructed (~1566-1606): `#ifdef MECK_CROSSPOINT_POC crosspoint_poc = new CrosspointPocScreen(); #endif`
- Add, modeled exactly on `gotoTextReader()` (~3133-3147, note how it calls `reader->enter(*_display)` then `setCurrScreen`):

```cpp
#ifdef MECK_CROSSPOINT_POC
void UITask::gotoCrosspointPoc() {
  if (!crosspoint_poc) return;
  crosspoint_poc->enter(*(GxEPDDisplay*)_display);
  setCurrScreen(crosspoint_poc);
}
#endif
```

(Confirm the exact `_display` member name and cast pattern from the neighboring gotoTextReader implementation and copy its idiom.)
- At the top of `gotoTextReader()`:

```cpp
#ifdef MECK_CROSSPOINT_POC
  gotoCrosspointPoc();  // PoC branch: the crosspoint engine replaces the old reader
  return;
#endif
```

This inherits every existing entry point (home tile 7, `E` key, touch) with zero extra routing. Note: `main.cpp` keeps `readerMode = ui_task.isOnTextReader()` (main.cpp:3508) which will now be false — that is desired for the PoC (keys flow through the normal `injectKey` → `curr->handleInput` path; verify while testing that arrow keys reach `handleInput`, and if the home screen swallows KEY_LEFT/KEY_RIGHT before dispatch, prefer `n`/`p`/space).

- [ ] **Step 5: Delete the smoke TU**

```bash
git rm examples/companion_radio/ui-new/CrosspointSmoke.cpp
```

- [ ] **Step 6: Build**

Run: `pio run -e meck_audio_standalone 2>&1 | tail -20`
Expected: SUCCESS. Record Flash/RAM (expect Flash +~100-200KB over Task 3 for the font family).

- [ ] **Step 7: Commit**

```bash
git add examples/companion_radio/ui-new/CrosspointPocScreen.h examples/companion_radio/ui-new/UITask.h examples/companion_radio/ui-new/UITask.cpp examples/companion_radio/main.cpp
git commit -m "[reader] add crosspoint poc reader screen behind MECK_CROSSPOINT_POC"
```

---

### Task 5: Flash and on-device validation

**Files:** none (validation only; findings go in `docs/superpowers/plans/2026-08-16-crosspoint-poc-results.md`)

- [ ] **Step 1: Produce the flashable image**

`pio run -e meck_audio_standalone` already ran `merge_firmware.py` (post script) — locate the merged image under `.pio/build/meck_audio_standalone/` (e.g. `firmware_merged.bin`; check the script's output naming). Hand it to Jared with the flash command used by the README (esptool at 0x0 for merged, or `pio run -e meck_audio_standalone -t upload` with the device on USB).

- [ ] **Step 2: Prepare the SD card**

Any DRM-free `.epub` copied into `/books/` on the SD card. Prefer one text-heavy book (e.g. a Project Gutenberg epub) for the first test; add one image-heavy book for the stretch checks.

- [ ] **Step 3: On-device checklist** (Jared executes; record results per line)

1. Device boots; home screen, contacts, channels all behave as stock.
2. Open Reader (tile 7 or `E`): PoC screen appears; a chapter build starts; first page of real book text renders at native 240×320 in NotoSerif 12.
3. Page forward/back (`n`/`p` or arrows or space); chapter skip `[` / `]`.
4. Typography sanity: word wrap, hyphenation, bold/italic where the book uses them; note lines-per-page (~9 expected — cramped is EXPECTED with the stock 150-DPI font; font regeneration is a follow-up, not a PoC failure).
5. Mesh keeps working while reading: have the second T-Deck send a channel message; toast should appear over the book page and the message should be in the channel history.
6. Serial monitor (`pio device monitor -b 115200`): no crash loops, note heap logs and any `ERR` lines during chapter builds.
7. Timing feel: page-turn latency, chapter-build duration for a normal chapter, ghosting after ~20 partial refreshes.
8. Exit reader (Esc/back), re-enter: section cache should make reopening near-instant; resume is page 0 (position persistence is out of PoC scope).

- [ ] **Step 4: Record results**

Write `docs/superpowers/plans/2026-08-16-crosspoint-poc-results.md` with the checklist outcomes, Flash/RAM numbers per task, and the list of every `// MECK-PORT:` edit that proved necessary beyond the two planned ones. Commit:

```bash
git add docs/superpowers/plans/2026-08-16-crosspoint-poc-results.md
git commit -m "[reader] record crosspoint poc validation results"
```

---

## Known deferred items (do NOT do these in the PoC)

- Font regeneration for 129 PPI (stock fonts render large; ~9 lines/page is expected).
- JPEGDEC upstream patches (progressive JPEGs in EPUBs may render corrupt).
- B/W image midtone fix (photos will look too dark; known ~20-line fix later).
- Deleting `TextReaderScreen`/`EpubProcessor`/`EpubZipReader` (full replacement happens after the PoC validates, gated per-board).
- Hyphenation/font flash curation, TXT reader port, TOC/bookmark UI, settings, position persistence, Max/T5S3 variants, upstream-PR packaging.
