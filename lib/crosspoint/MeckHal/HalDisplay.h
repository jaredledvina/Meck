#pragma once
#include <Arduino.h>

// MECK-PORT: Meck-native replacement for crosspoint's lib/hal/HalDisplay.
// Public surface mirrors upstream exactly (GfxRenderer and the Epub engine
// compile against it unchanged), but instead of driving a freeink-sdk panel it
// owns a plain 1-bpp framebuffer (MSB-first, row-major, set bit = white — the
// same convention GxEPD2 uses). The PoC reader screen blits this buffer into
// Meck's GxEPD2 frame during UIScreen::render(), so UITask keeps owning the
// panel and mesh toasts still composite over book pages ("deferred push").
//
// EINK_WIDTH / EINK_HEIGHT come from the variant build flags (240x320 on the
// T-Deck Pro and T-Deck Max).
//
// Upstream declares `extern HalDisplay display;` — deliberately NOT reproduced
// here: Meck defines a global `display` of type GxEPDDisplay, and C++ global
// variable symbols are not type-mangled, so a mismatched extern would silently
// bind to it. Use crosspointHalDisplay() instead.

class HalDisplay {
 public:
  HalDisplay();
  ~HalDisplay();

  // Refresh modes (upstream contract; the shim maps them all to "mark dirty")
  enum RefreshMode {
    FULL_REFRESH,  // Full refresh with complete waveform
    HALF_REFRESH,  // Half refresh - balanced quality and speed
    FAST_REFRESH   // Fast refresh using custom LUT
  };

  void begin(bool seamless = false);

  // Display dimensions
  static constexpr uint16_t DISPLAY_WIDTH = EINK_WIDTH;
  static constexpr uint16_t DISPLAY_HEIGHT = EINK_HEIGHT;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;

  // Frame buffer operations
  void clearScreen(uint8_t color = 0xFF) const;
  void drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                 bool fromProgmem = false) const;
  void drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                            bool fromProgmem = false) const;

  void displayBuffer(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  void displayBufferAsync(RefreshMode mode = RefreshMode::FAST_REFRESH);
  void waitRefreshComplete();
  bool supportsAsyncRefresh() const;
  void refreshDisplay(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);

  void setInverted(bool inverted);
  bool toggleInverted();
  bool isInverted() const;

  void deepSleep();
  void setBusyWaitSliceHook(bool (*sliceHook)(int8_t busyPin, uint8_t busyLevel));

  uint8_t* getFrameBuffer() const;
  uint8_t* lendFrameBufferStorage(uint32_t* sizeOut);
  void returnFrameBufferStorage();

  // Grayscale surface: the GDEQ031T10 is mono; every entry point is a no-op
  // and every capability predicate answers false. The engine's BW fallback
  // paths handle the rest.
  void preconditionGrayscale();
  void preconditionGrayscale(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
  void displayGrayscaleBase(RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);
  void copyGrayscaleBuffers(const uint8_t* lsbBuffer, const uint8_t* msbBuffer);
  void copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer);
  void copyGrayscaleMsbBuffers(const uint8_t* msbBuffer);
  void cleanupGrayscaleBuffers(const uint8_t* bwBuffer);
  void displayGrayBuffer(bool turnOffScreen = false);
  void writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows);
  bool supportsStripGrayscale() const;
  bool combinesGrayscaleBase() const;

  // Runtime geometry passthrough
  uint16_t getDisplayWidth() const;
  uint16_t getDisplayHeight() const;
  uint16_t getDisplayWidthBytes() const;
  uint32_t getBufferSize() const;

  // MECK-PORT additions: deferred-push handshake for the PoC screen. Any
  // engine call that would refresh the panel just marks the buffer dirty; the
  // screen blits + clears the flag from inside UITask's frame cycle.
  bool isDirty() const { return dirty_; }
  void clearDirty() { dirty_ = false; }

 private:
  uint8_t* frameBuffer_ = nullptr;
  bool inverted_ = false;
  bool dirty_ = false;
};

HalDisplay& crosspointHalDisplay();
