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
- Epub/Epub/css/CssParser.cpp — std::from_chars<float> -> strtof; constexpr
  iequalsAscii -> inline (std::equal not constexpr pre-C++20); heterogeneous
  unordered_map lookups materialize their keys (P0919 is C++20). Hash/equal
  semantics unchanged.
- Epub/Epub/blocks/TextBlock.cpp, Epub/Epub/parsers/ChapterHtmlSlimParser.cpp —
  `../../../../src/fontIds.h` -> `<fontIds.h>` (vendored at MeckHal/fontIds.h)
- JpegToBmpConverter/JpegToBmpConverter.cpp, PngToBmpConverter/PngToBmpConverter.cpp —
  upstream `display` global -> crosspointHalDisplay() accessor (Meck owns a
  global named `display` of a different type)
- GfxRenderer/GfxRenderer.cpp (drawBitmap BW path) and
  Epub/Epub/converters/DirectPixelWriter.h — mono-panel midtones: dither
  levels 1/2 map to 75%/25% ordered masks instead of collapsing to solid black
- EpdFont/builtinFonts/notoserif_{8,9,10}_*.h — Meck-generated additions (not
  upstream files): NotoSerif reading sizes for the T-Deck Pro's 129-PPI panel,
  produced with the vendored fontconvert.py using the same flags as the stock
  reader fonts (--2bit --compress --pnum). Noto sources are OFL-1.1
  (builtinFonts/source/NotoSerif/OFL.txt).

Engine build flags carried in variants/lilygo_tdeck_pro/platformio.ini:
-std=gnu++17, -DXML_GE=0, -DXML_CONTEXT_BYTES=1024,
-DPNG_MAX_BUFFERED_PIXELS=16416, -DENABLE_SERIAL_LOG, -DLOG_LEVEL=1

MeckHal/ is Meck-original replacement code (not vendored): HalDisplay over a
plain 1bpp framebuffer blitted through Meck's GxEPD2 pipeline, HalStorage over
Arduino SD.h, BoardConfig/HalGPIO stubs, fontIds.h copied from crosspoint src/.

Caution for Meck code: never include the vendored Logging/Logging.h from
application sources -- it ends with `#define Serial MySerialImpl::instance`
(crosspoint's raw-Serial deprecation shim), which silently rewrites every
subsequent `Serial` reference in the including translation unit.
