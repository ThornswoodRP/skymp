#pragma once
#include <algorithm>
#include <atomic>

/*
  THORNSWOOD PATCH. The page shown at start has its own cursor until the game
  has one to give (Thornswood #10410).

  The character choice is on the screen from the page's first picture, and the
  page's cursor, presses and focus came only from the game: its Cursor Menu,
  its menu cursor and its reads of the mouse. None of those exist before the
  game's data has loaded. Read on 27 Dec 2026 from a start on 24 Dec: the
  first picture at 11:10:17.863, the game's first read of the mouse at
  11:10:24.067, its Cursor Menu at 11:10:25.082, so for 7.2 s the choice was
  up with no cursor and took no click.

  The Windows pointer works through all of it. In eleven starts between 22 and
  26 Dec the game's menu cursor was still at the middle of the window at the
  data load while the pointer was wherever the person had moved it, and it
  went on moving after the game had acquired the mouse. So from the moment
  the page is shown at start its cursor is the Windows pointer, and the first
  time the game's Cursor Menu is up the game takes the last point drawn.
  The page follows the game's cursor from there on.

  This holds the two rules of that: whose the cursor is, and where in the page
  the pointer is. Nothing here knows Windows, the game or the browser, which
  is what lets unit\platform_lib_tests run it.
*/
class StartCursor
{
public:
  struct Place
  {
    // Whether the cursor is drawn there and a press may land there.
    bool shown = false;
    float x = -1.f;
    float y = -1.f;
  };

  // The page was shown before the game's data loaded.
  void Begin()
  {
    Presented({});
    ours = true;
  }

  // Whether the page's cursor is the Windows pointer now, and not the game's
  // menu cursor.
  bool Ours() const { return ours; }

  // The game's Cursor Menu is up. True once, for the caller that is to put
  // the game's cursor where this one is.
  bool HandOver() { return ours.exchange(false); }

  // Thornswood #11280. Acquiring the mouse can put the Windows pointer
  // back in the middle before the first poll, with zero motion. The last
  // arrow the player saw is the point to click and give the game. Publish
  // both coordinates together across the render and input threads.
  void Presented(Place place)
  {
    tip.store(place.shown ? Tip{ place.x, place.y } : Tip{});
  }

  Place AtTip(Place pointer) const
  {
    const auto drawn = tip.load();
    if (!pointer.shown || drawn.x < 0 || drawn.y < 0)
      return pointer;
    return { true, drawn.x, drawn.y };
  }

  // Where in a page of pageW by pageH the pointer is, given in the client
  // area of a window that shows the whole page in clientW by clientH. Not
  // shown while the pointer is outside the window or another program is in
  // front; the place is then the nearest one in the page, for the button that
  // is let go out there. Not shown and nowhere while a size is not known yet.
  static Place OnPage(int pointerX, int pointerY, bool inFront, int clientW,
                      int clientH, int pageW, int pageH)
  {
    Place place;
    if (clientW <= 0 || clientH <= 0 || pageW <= 0 || pageH <= 0) {
      return place;
    }
    const int x = std::clamp(pointerX, 0, clientW - 1);
    const int y = std::clamp(pointerY, 0, clientH - 1);
    place.shown = inFront && x == pointerX && y == pointerY;
    place.x = static_cast<float>(x) * pageW / clientW;
    place.y = static_cast<float>(y) * pageH / clientH;
    return place;
  }

private:
  struct Tip
  {
    float x = -1.f;
    float y = -1.f;
  };
  std::atomic<Tip> tip{ Tip{} };
  std::atomic<bool> ours{ false };
};
