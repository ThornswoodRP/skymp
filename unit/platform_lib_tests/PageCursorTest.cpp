#include <catch2/catch_all.hpp>

#include "PageCursor.h"

// THORNSWOOD PATCH: the tip of the page's arrow is on the point a press lands
// on. SpriteBatch puts the picture's origin, given in the picture's own
// pixels, at the position and scales the picture around it, so a pixel p of
// the picture is drawn at position + (p - origin) * scale.

namespace {
struct Screen
{
  float width, height;
};

float Drawn(float position, float pixel, float origin, float scale)
{
  return position + (pixel - origin) * scale;
}
}

TEST_CASE("The arrow's tip is on the point at every size of screen",
          "[PageCursor]")
{
  for (const Screen s :
       { Screen{ 1280, 720 }, Screen{ 1920, 1080 }, Screen{ 1920, 1200 },
         Screen{ 2560, 1440 }, Screen{ 3440, 1440 }, Screen{ 3840, 2160 },
         Screen{ 5120, 1440 } }) {
    const float scale = PageCursor::Scale(s.width, s.height);
    CAPTURE(s.width, s.height, scale);
    REQUIRE(scale > 0.f);
    // The tip of the picture is pixel 24,25, wherever the point is.
    REQUIRE(Drawn(1432.f, 24.f, PageCursor::kTipX, scale) == 1432.f);
    REQUIRE(Drawn(502.f, 25.f, PageCursor::kTipY, scale) == 502.f);
  }
}

TEST_CASE("The arrow grows with the height of a wide screen, and with the "
          "width of a narrow one",
          "[PageCursor]")
{
  REQUIRE(PageCursor::Scale(1920, 1080) == Catch::Approx(1.f));
  REQUIRE(PageCursor::Scale(3840, 2160) == Catch::Approx(2.f));
  REQUIRE(PageCursor::Scale(3440, 1440) == Catch::Approx(1440.f / 1080.f));
  REQUIRE(PageCursor::Scale(1920, 1200) == Catch::Approx(1.f));
}
