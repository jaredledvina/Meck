#pragma once
#include <cstdint>
// MECK-PORT: minimal stand-in for freeink-sdk BoardConfig. The engine's only
// uses are GfxRenderer::getOrientedViewableTRBL() reading bezel insets
// (GfxRenderer.cpp:2261) and an unused include in Logging.cpp. The T-Deck Pro
// panel is fully viewable: all insets zero.
//
// Shaped to dodge a GCC 8.4 quirk: an inline static member of a class type
// whose members carry default member initializers trips "default member
// initializer required before the end of its enclosing class". Definition of
// ACTIVE lives in HalDisplay.cpp.
struct BoardConfig {
  struct ViewableInsets {
    int16_t top;
    int16_t right;
    int16_t bottom;
    int16_t left;
  };
  struct Profile {
    ViewableInsets viewableInsets;
  };
  static const Profile ACTIVE;
};
