#include <catch2/catch_all.hpp>

#include "PagePresses.h"

#include <cstddef>
#include <vector>

// THORNSWOOD PATCH (Thornswood #7481): a press reaches the in-game page only
// where its cursor was drawn, and its up only with its down.
//
// The pretend listener below does what MyInputListener does with the
// answers: hands the page the change when Press says so. A click the page
// gets while no cursor was drawn, or half a click, is the fault.

namespace {
constexpr size_t kPressLeft = 0;
constexpr size_t kPressRight = 2;

struct PressPage
{
  std::vector<size_t> downs, ups;
};

void PressButton(PagePresses& p, PressPage& page, size_t button, bool down,
                 bool cursorDrawn)
{
  if (p.Press(button, down, cursorDrawn))
    (down ? page.downs : page.ups).push_back(button);
}
}

TEST_CASE("A click where the cursor is drawn reaches the page whole",
          "[PagePresses]")
{
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressLeft, true, true);
  REQUIRE(p.PageHolds(kPressLeft));
  PressButton(p, page, kPressLeft, false, true);
  REQUIRE(page.downs == std::vector<size_t>{ kPressLeft });
  REQUIRE(page.ups == std::vector<size_t>{ kPressLeft });
  REQUIRE_FALSE(p.PageHolds(kPressLeft));
}

TEST_CASE("A click made before any cursor was drawn never reaches the page",
          "[PagePresses]")
{
  // The 4:55 PM start on 28 Nov: the button was down on the game's first
  // read of the mouse after the data load, before a frame had drawn the
  // cursor, and came up 77 ms later, by when it was drawn.
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressLeft, true, false);
  PressButton(p, page, kPressLeft, false, true);
  REQUIRE(page.downs.empty());
  REQUIRE(page.ups.empty());
  REQUIRE_FALSE(p.PageHolds(kPressLeft));
}

TEST_CASE("The next click once the cursor is drawn goes through",
          "[PagePresses]")
{
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressLeft, true, false);
  PressButton(p, page, kPressLeft, false, false);
  PressButton(p, page, kPressLeft, true, true);
  PressButton(p, page, kPressLeft, false, true);
  REQUIRE(page.downs == std::vector<size_t>{ kPressLeft });
  REQUIRE(page.ups == std::vector<size_t>{ kPressLeft });
}

TEST_CASE("A click begun with the cursor drawn finishes after it is gone",
          "[PagePresses]")
{
  // The Cursor Menu can close between the down and the up (a focus handed
  // from one panel to the next); the page still hears the button come up,
  // or it would think it held for the rest of the session.
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressLeft, true, true);
  PressButton(p, page, kPressLeft, false, false);
  REQUIRE(page.downs == std::vector<size_t>{ kPressLeft });
  REQUIRE(page.ups == std::vector<size_t>{ kPressLeft });
}

TEST_CASE("Each button is its own press", "[PagePresses]")
{
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressRight, true, false);
  PressButton(p, page, kPressLeft, true, true);
  PressButton(p, page, kPressRight, false, true);
  PressButton(p, page, kPressLeft, false, true);
  REQUIRE(page.downs == std::vector<size_t>{ kPressLeft });
  REQUIRE(page.ups == std::vector<size_t>{ kPressLeft });
}

TEST_CASE("An up with no down handed over is not handed over", "[PagePresses]")
{
  // The button went down while the game had the mouse and came up after a
  // panel took the focus.
  PagePresses p;
  PressPage page;
  PressButton(p, page, kPressLeft, false, true);
  REQUIRE(page.ups.empty());
  REQUIRE_FALSE(p.Press(7, true, true));
}
