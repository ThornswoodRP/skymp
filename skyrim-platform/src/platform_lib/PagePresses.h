#pragma once
#include <array>
#include <cstddef>

/*
  THORNSWOOD PATCH. A press reaches the in-game page only where its cursor
  was drawn (Thornswood #7481).

  A tester on main, 28 Nov 2026: "when i get to the character selection
  screen and try to delete a character, my cursor doesnt show up for a few
  seconds, but still selects a character even tho i cant see it". Their
  5:51 PM start forgot a character 2.2 s after the choice came up, and a
  click 1.5 s later made a new character in the slot it had just emptied.

  The page's cursor is drawn by DX11RenderHandler at the place
  MyChromiumApp::InjectMouseMove last gave it, and MyInputListener
  (platform_se/skyrim_platform/main.cpp) gave it a place only when the mouse
  moved with the Cursor Menu up, and took it away on every frame the Cursor
  Menu was down. But it handed the page every press, at the game's menu
  cursor, whenever the page had the focus. So after the Cursor Menu came up
  under the page, and until the mouse moved, nothing was drawn and a click
  still landed, at the middle of the screen when the page has just taken the
  focus. Read from twenty starts of 28 and 29 Nov: in four the game first
  read the mouse 1.4 to 3.2 s after the page took the focus at the data
  load, the tester's 6:05 PM start among them, and in a fifth (4:55 PM, 28
  Nov) the game window was behind another until a click brought it to the
  front. That click was down on the game's first read of the mouse, before
  any frame had drawn a cursor, and picked the slot drawn at the middle
  0.2 s later.

  The listener now places the cursor on every update the Cursor Menu is up,
  so it is drawn as the menu comes up rather than at the first move, and
  this is the press half: a button going down is handed to the page only if
  the frame before it drew the page's cursor, and a button coming up only if
  its going down was handed over. A press nobody could aim is not half
  delivered either: its up is held back with its down.

  Buttons are 0 left, 1 middle, 2 right, as MouseButton numbers them there.
  Nothing here knows Windows or the browser, which is what lets
  unit\platform_lib_tests run it.
*/
class PagePresses
{
public:
  static constexpr size_t kButtons = 3;

  // A button went down or came up while the page has the focus.
  // cursorDrawn is whether the last frame drew the page's cursor. Returns
  // whether the page is handed this change.
  bool Press(size_t button, bool down, bool cursorDrawn)
  {
    if (button >= kButtons) {
      return false;
    }
    if (down) {
      handed[button] = cursorDrawn;
      return cursorDrawn;
    }
    const bool up = handed[button];
    handed[button] = false;
    return up;
  }

  // Whether the page was handed this button going down and not yet its up.
  bool PageHolds(size_t button) const
  {
    return button < kButtons && handed[button];
  }

private:
  std::array<bool, kButtons> handed{};
};
