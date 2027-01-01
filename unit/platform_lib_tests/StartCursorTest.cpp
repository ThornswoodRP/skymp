#include <catch2/catch_all.hpp>

#include "PagePresses.h"
#include "StartCursor.h"

// THORNSWOOD PATCH (Thornswood #10410): the page shown at start has a cursor
// of its own until the game has one to give.

TEST_CASE("A page not shown at start never has a cursor of its own",
          "[StartCursor]")
{
  StartCursor cursor;
  REQUIRE_FALSE(cursor.Ours());
  REQUIRE_FALSE(cursor.HandOver());
}

TEST_CASE("The page shown at start keeps its cursor until the game's is up, "
          "and gives it up once and for good",
          "[StartCursor]")
{
  StartCursor cursor;
  cursor.Begin();
  REQUIRE(cursor.Ours());
  REQUIRE(cursor.HandOver());
  REQUIRE_FALSE(cursor.Ours());
  // The Cursor Menu closes and opens three times in the first 170 ms.
  REQUIRE_FALSE(cursor.HandOver());
  REQUIRE_FALSE(cursor.Ours());
}

TEST_CASE("The cursor is where the pointer is", "[StartCursor]")
{
  // The 13:07 start on 24 Dec: the pointer at 923,854 of 1920x1080 while the
  // game's menu cursor was still at 960,540.
  const auto place =
    StartCursor::OnPage(923, 854, true, 1920, 1080, 1920, 1080);
  REQUIRE(place.shown);
  REQUIRE(place.x == 923.f);
  REQUIRE(place.y == 854.f);
}

TEST_CASE("Acquiring a mouse at the centre keeps the first click on the "
          "character under the arrow",
          "[StartCursor]")
{
  StartCursor cursor;
  cursor.Begin();
  PagePresses presses;
  // One press reached the game the same millisecond it took the mouse.
  const auto overCharacter =
    StartCursor::OnPage(1460, 450, true, 1920, 1080, 1920, 1080);
  cursor.Presented(overCharacter);
  const auto acquired =
    StartCursor::OnPage(960, 540, true, 1920, 1080, 1920, 1080);
  const auto before = cursor.AtTip(acquired);
  REQUIRE(before.shown);
  REQUIRE(before.x == overCharacter.x);
  REQUIRE(before.y == overCharacter.y);

  const bool downBeforeHandoff = GENERATE(true, false);
  if (downBeforeHandoff)
    REQUIRE(presses.Press(0, true, before.shown));
  const auto game = cursor.AtTip(acquired);
  REQUIRE(cursor.HandOver());
  REQUIRE(presses.PageHolds(0) == downBeforeHandoff);
  if (!downBeforeHandoff)
    REQUIRE(presses.Press(0, true, game.shown));
  REQUIRE(game.x == before.x);
  REQUIRE(game.y == before.y);
  REQUIRE(presses.Press(0, false, game.shown));
  REQUIRE_FALSE(presses.Press(0, false, game.shown));
  REQUIRE_FALSE(cursor.HandOver());
}

TEST_CASE("The latest visible arrow replaces the old one, including at "
          "a scaled size",
          "[StartCursor]")
{
  StartCursor cursor;
  cursor.Begin();
  const auto live = StartCursor::OnPage(100, 200, true, 1280, 720, 1920, 1080);
  REQUIRE(cursor.AtTip(live).x == 150.f);
  cursor.Presented(live);
  cursor.Presented(StartCursor::OnPage(503, 301, true, 1280, 720, 1920, 1080));
  REQUIRE(cursor.AtTip(live).x == 754.5f);
  REQUIRE(cursor.AtTip(live).y == 451.5f);
  // Moving to the centre on purpose is valid too.
  cursor.Presented({ true, 960.f, 540.f });
  REQUIRE(cursor.AtTip(live).x == 960.f);
  REQUIRE(cursor.AtTip(live).y == 540.f);
  cursor.Presented({});
  REQUIRE(cursor.AtTip(live).x == live.x);
  cursor.Presented({ true, 1920.f, 1000.f });
  cursor.Begin();
  REQUIRE(cursor.AtTip(live).x == live.x);
}

TEST_CASE("A hidden or unfocused pointer never revives a previous arrow",
          "[StartCursor]")
{
  StartCursor cursor;
  cursor.Begin();
  cursor.Presented({ true, 2300.f, 540.f });
  const auto outside =
    StartCursor::OnPage(-1, 81, true, 3440, 1440, 3440, 1440);
  REQUIRE_FALSE(cursor.AtTip(outside).shown);
  REQUIRE(cursor.AtTip(outside).x == 0.f);
  REQUIRE_FALSE(cursor.AtTip({ false, 960.f, 540.f }).shown);
  REQUIRE_FALSE(cursor.AtTip({}).shown);
}

TEST_CASE("A window drawn at another size than the page's is scaled",
          "[StartCursor]")
{
  const auto place =
    StartCursor::OnPage(640, 360, true, 1280, 720, 3840, 2160);
  REQUIRE(place.shown);
  REQUIRE(place.x == 1920.f);
  REQUIRE(place.y == 1080.f);
}

TEST_CASE("The window's own corners are in the page", "[StartCursor]")
{
  REQUIRE(StartCursor::OnPage(0, 0, true, 1920, 1080, 1920, 1080).shown);
  const auto last =
    StartCursor::OnPage(1919, 1079, true, 1920, 1080, 1920, 1080);
  REQUIRE(last.shown);
  REQUIRE(last.x == 1919.f);
  REQUIRE(last.y == 1079.f);
}

TEST_CASE("Outside the window no cursor is shown, and a button let go there "
          "comes up at the page's nearest edge",
          "[StartCursor]")
{
  const auto right =
    StartCursor::OnPage(2500, 400, true, 1920, 1080, 1920, 1080);
  REQUIRE_FALSE(right.shown);
  REQUIRE(right.x == 1919.f);
  REQUIRE(right.y == 400.f);
  const auto above =
    StartCursor::OnPage(300, -20, true, 1920, 1080, 1920, 1080);
  REQUIRE_FALSE(above.shown);
  REQUIRE(above.x == 300.f);
  REQUIRE(above.y == 0.f);
}

TEST_CASE("No cursor is shown while another program is in front",
          "[StartCursor]")
{
  REQUIRE_FALSE(
    StartCursor::OnPage(500, 500, false, 1920, 1080, 1920, 1080).shown);
}

TEST_CASE("No cursor is shown before the page's or the window's size is known",
          "[StartCursor]")
{
  REQUIRE_FALSE(StartCursor::OnPage(5, 5, true, 1920, 1080, 0, 0).shown);
  const auto minimised = StartCursor::OnPage(5, 5, true, 0, 0, 1920, 1080);
  REQUIRE_FALSE(minimised.shown);
  REQUIRE(minimised.x == -1.f);
}
