// MECK-PORT: see HalDisplay.h. Framebuffer-only implementation; no panel I/O.
#include "HalDisplay.h"

#include "BoardConfig.h"

#include <cstdlib>
#include <cstring>

// All insets zero: the T-Deck Pro panel has no bezel-occluded rows/columns.
const BoardConfig::Profile BoardConfig::ACTIVE = {{0, 0, 0, 0}};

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

// Blit semantics mirror freeink-sdk FreeInkDisplay::blitImage (per-pixel path):
// source is 1bpp MSB-first, 1 = white / 0 = black; opaque copies both colors,
// transparent paints black pixels only.
static void blitImage(uint8_t* frameBuffer, const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                      bool fromProgmem, bool transparent) {
  if (!frameBuffer || !imageData) return;
  const uint32_t imageWidthBytes = (static_cast<uint32_t>(w) + 7) / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint32_t destY = static_cast<uint32_t>(y) + row;
    if (destY >= HalDisplay::DISPLAY_HEIGHT) break;
    const uint32_t srcRow = static_cast<uint32_t>(row) * imageWidthBytes;
    const uint32_t destRow = destY * HalDisplay::DISPLAY_WIDTH_BYTES;
    for (uint16_t col = 0; col < w; col++) {
      const uint32_t destX = static_cast<uint32_t>(x) + col;
      if (destX >= HalDisplay::DISPLAY_WIDTH) break;
      const uint8_t srcByte =
          fromProgmem ? pgm_read_byte(&imageData[srcRow + (col >> 3)]) : imageData[srcRow + (col >> 3)];
      const bool white = (srcByte >> (7 - (col & 7))) & 1;
      const uint8_t mask = static_cast<uint8_t>(0x80 >> (destX & 7));
      uint8_t& cell = frameBuffer[destRow + (destX >> 3)];
      if (transparent) {
        if (!white) cell &= static_cast<uint8_t>(~mask);
      } else {
        if (white)
          cell |= mask;
        else
          cell &= static_cast<uint8_t>(~mask);
      }
    }
  }
}

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool fromProgmem) const {
  blitImage(frameBuffer_, imageData, x, y, w, h, fromProgmem, /*transparent=*/false);
}

void HalDisplay::drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      bool fromProgmem) const {
  blitImage(frameBuffer_, imageData, x, y, w, h, fromProgmem, /*transparent=*/true);
}

void HalDisplay::displayBuffer(RefreshMode, bool) { dirty_ = true; }
void HalDisplay::displayBufferAsync(RefreshMode) { dirty_ = true; }
void HalDisplay::refreshDisplay(RefreshMode, bool) { dirty_ = true; }
void HalDisplay::waitRefreshComplete() {}
bool HalDisplay::supportsAsyncRefresh() const { return false; }

void HalDisplay::setInverted(bool inverted) { inverted_ = inverted; }
bool HalDisplay::toggleInverted() {
  inverted_ = !inverted_;
  return inverted_;
}
bool HalDisplay::isInverted() const { return inverted_; }

void HalDisplay::deepSleep() {}
void HalDisplay::setBusyWaitSliceHook(bool (*)(int8_t, uint8_t)) {}

uint8_t* HalDisplay::getFrameBuffer() const { return frameBuffer_; }

// Framebuffer loan: refuse it. buildscratch::claim() has a heap fallback when
// no loan is active, and 8MB PSRAM makes the loan pointless on this hardware.
uint8_t* HalDisplay::lendFrameBufferStorage(uint32_t*) { return nullptr; }
void HalDisplay::returnFrameBufferStorage() {}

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

uint16_t HalDisplay::getDisplayWidth() const { return DISPLAY_WIDTH; }
uint16_t HalDisplay::getDisplayHeight() const { return DISPLAY_HEIGHT; }
uint16_t HalDisplay::getDisplayWidthBytes() const { return DISPLAY_WIDTH_BYTES; }
uint32_t HalDisplay::getBufferSize() const { return BUFFER_SIZE; }
