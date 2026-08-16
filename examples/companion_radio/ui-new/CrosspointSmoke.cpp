// MECK-PORT: temporary compile gate for the vendored crosspoint engine.
// Forces the LDF to build and link the whole engine inside Meck firmware.
// Replaced by CrosspointPocScreen in the next commit.
#ifdef MECK_CROSSPOINT_POC
#include <Epub.h>
#include <Epub/Page.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/Section.h>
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
