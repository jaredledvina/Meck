# Crosspoint PoC — Validation Results (2026-08-16)

## Verdict

**PoC works on hardware.** The vendored crosspoint engine renders real EPUB
pages at native 240x320 inside Meck (meck_audio_standalone) on a LilyGo T-Deck
Pro (Audio V1). Page turns work via keyboard (space/n/p/arrows) and touch
(tap right/left, swipe). Serial capture confirms keyboard page turns each
followed by a partial-refresh cycle; user confirmed visually ("Holy shit it
worked!").

## Size

| Stage | Flash | RAM (static) |
|---|---|---|
| Baseline (1e5883a0) | 2,603,633 B (39.7%) | 24.6% |
| + engine linked (Task 3) | 3,192,141 B (48.7%) | 26.5% |
| + PoC screen + NotoSerif 12 family (Task 4) | 3,711,425 B (56.6%) | 28.0% |

~2.8 MB headroom remains in the 6.5 MB OTA slot. Boot heap after setup with
engine linked: 240,848 B free internal, largest block 212,980 B.

## Defects found and fixed during on-device validation

All were in the new PoC integration layer, none in the vendored engine:

1. **Invisible reader (the "touch is broken" report).** Meck's
   `GxEPDDisplay::endFrame()` pushes to the panel only when the frame's
   draw-call CRC differs from the last frame. A frame drawn entirely through
   raw (untracked) calls hashes to exactly 0 — which is also the
   `invalidateFrameCRC()` sentinel value — so the comparison always matched
   and the panel never refreshed. The reader ran perfectly from the first
   flash; its frames never left RAM. Fix: draw the footer via
   `drawTextRawTracked()` so the page number/build progress fingerprints each
   frame. **Note for the real port:** any full-raw-blit screen hits this;
   consider fixing `invalidateFrameCRC()` upstream to use a non-zero sentinel.
2. **Blank text: FontDecompressor never wired.** Built-in Noto fonts are
   DEFLATE-compressed; glyph draws need
   `FontDecompressor.init()` → `FontCacheManager.setFontDecompressor()` →
   `renderer.setFontCacheManager()` (crosspoint `src/main.cpp:311-315`).
   Without it every glyph returns null (`[GFX] Compressed font but no
   FontDecompressor set`).
3. **Footer overflow starved the main loop.** Footer text drawn with the 12pt
   engine font (34 px line box) at y=304 spilled past row 320; every
   out-of-bounds pixel logged `[GFX] !! Outside range` at ~5 ms/line —
   seconds of serial spam per render, re-rendered every 300 ms during builds.
   Made touch feel dead. Fix: 5x7 raw font footer inside bounds; chapter
   builds moved to `poll()`; render cadence 1500 ms while building.
4. **Global letter shortcuts ate reader keys.** `c` opened Contacts from
   inside the reader. main.cpp routes bare letters as global shortcuts before
   the current screen sees them; the old reader was exempted via the
   `readerMode` block. Fix: equivalent bypass for `isOnCrosspointPoc()`.
5. **LDF didn't follow nested includes.** `UITask.cpp → CrosspointPocScreen.h
   → <Epub.h>` wasn't enough for PlatformIO's chain-mode dependency finder;
   engine includes must appear first-level in a compiled source file.

## Touch investigation (resolved as not-a-bug)

The CST328 was found at 0x1A and streamed valid coordinates in every capture.
Upstream issue pelgraine/Meck#27 ("Touchscreen not working", needs "hyn"
builds) is a different hardware variant whose controller never ACKs — not this
unit. All "touch broken" symptoms were defects 1 and 3 above.

## Still open / expected quirks (deferred by plan)

- Fonts render large (~9 lines/page): stock fonts are 150-DPI-baked for
  ~220 PPI panels; regeneration for 129 PPI is the next big UX win.
- Stale caches from the broken sessions may reference images that were never
  extracted (`img_0_0.jpeg does not exist`); the in-reader `c` key clears the
  book's cache and rebuilds. Needs one clean-cache pass to confirm images.
- Mesh-RX toast over an open book page: not yet exercised (needs the second
  T-Deck).
- Refresh/ghosting cadence, page-turn latency measurements: not yet recorded.
- JPEGDEC upstream patches, B/W image midtone fix, PNGdec pinning: deferred.

## MECK-PORT patch inventory

See `lib/crosspoint/VENDORED.md` — 2 planned C++17 backports plus mechanical
fixes (display-global renames in the two cover converters, two fontIds
include relocations, CssParser constexpr + 3 heterogeneous-lookup sites,
expat config defines in build flags).
