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
