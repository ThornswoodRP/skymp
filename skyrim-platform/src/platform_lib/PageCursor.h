#pragma once
#include <algorithm>

/*
  THORNSWOOD PATCH. Where the page's cursor is drawn, so that the tip of its
  arrow is on the point a press lands on, at every size of screen.

  The arrow is a picture of 102 by 102 with its tip at 24,25, and it is drawn
  larger on a larger screen. It used to be drawn with its corner a fixed 24,25
  pixels from the point, whatever the size, so the tip was on the point only
  at 1920 pixels wide. At 3440 by 1440 the picture was drawn at 1.79 times its
  size, the tip 43,45 from the corner, and so 19 pixels right of the point and
  20 below it. A person points with the tip, so they pressed 20 pixels above
  and left of what they aimed at: read from 133 presses on such a screen on
  24 Dec 2026, one was held back and all the others reached the page, eight of
  them on the same button, a little further right and down each time.

  The size follows the height, and the width where a screen is narrower than
  16:9, as the page's own sizes and Skyrim's do. It followed the width alone,
  which drew it a third too large on a 21:9 screen.

  Nothing here knows Direct3D, which is what lets unit\platform_lib_tests run
  it.
*/
namespace PageCursor {
// The arrow's tip, in the picture's own pixels (assets/cursor.png).
constexpr float kTipX = 24.f;
constexpr float kTipY = 25.f;

// How many times its own size the picture is drawn on a page of this size.
inline float Scale(float width, float height)
{
  return (std::min)(width / 1920.f, height / 1080.f);
}
}
