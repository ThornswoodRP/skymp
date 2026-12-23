// Thornswood #3130. LoadingScreen.h, what SkyrimPlatform tells the page when
// its loading screen goes up and down (BrowserApiTilted::OnLoadingScreen,
// MyLoadHandler::OnLoadEnd) and when it draws the page (DX11RenderHandler).
// Prints the two scripts for test_loading_screen_native.js to run in a
// stand-in window, one per line.
#include <cassert>
#include <iostream>
#include "LoadingScreen.h"

int main()
{
  // Drawn when a plugin made the page visible, and while the game loads.
  assert(!LoadingScreen::ShouldDraw(false, false));
  assert(LoadingScreen::ShouldDraw(true, false));
  assert(LoadingScreen::ShouldDraw(false, true));
  assert(LoadingScreen::ShouldDraw(true, true));

  // The game's own picture is cleared only while the game loads, to the
  // page's dark, opaque (#0b0907, thornswood-loadscreen.js).
  assert(!LoadingScreen::ShouldCover(false));
  assert(LoadingScreen::ShouldCover(true));
  assert(LoadingScreen::kCover[0] == 11.f / 255.f);
  assert(LoadingScreen::kCover[1] == 9.f / 255.f);
  assert(LoadingScreen::kCover[2] == 7.f / 255.f);
  assert(LoadingScreen::kCover[3] == 1.f);

  // Thornswood #10187. The plugins' texts, the names over heads among them, are
  // drawn only with the world on the screen: not in a load, and not on the
  // black the Fader Menu keeps before and after it.
  assert(LoadingScreen::ShouldDrawTexts(false, false));
  assert(!LoadingScreen::ShouldDrawTexts(true, false));
  assert(!LoadingScreen::ShouldDrawTexts(true, true));
  assert(!LoadingScreen::ShouldDrawTexts(false, true));

  // Thornswood #10193. The loading screen comes down with the world, not with
  // the Loading Menu. The order is the one in the log of 23 Dec 2026.
  using Cover = LoadingScreen::Cover;
  using Menu = Cover::Menu;
  {
    Cover c;
    assert(c.Tell(Menu::Loading, true));
    assert(c.Tell(Menu::Fader, true));
    assert(c.Tell(Menu::Loading, false)); // black: still up
    assert(!c.Tell(Menu::Fader, false));  // the world
    assert(!c.Tell(Menu::Fader, true));   // a fade with no load
    assert(!c.Tell(Menu::Fader, false));
    // No fade after the load, then a second close of the Fader Menu.
    assert(c.Tell(Menu::Loading, true));
    assert(!c.Tell(Menu::Loading, false));
    assert(!c.Tell(Menu::Fader, false));
  }
  // From the main menu into the world: the Fader Menu closes and opens again.
  {
    Cover c;
    assert(!c.Tell(Menu::Fader, true));
    assert(!c.Tell(Menu::Main, true));
    assert(!c.Tell(Menu::Fader, false));
    assert(!c.Tell(Menu::Main, false));
    assert(c.Tell(Menu::Loading, true));
    assert(c.Tell(Menu::Fader, true));
    assert(c.Tell(Menu::Loading, false));
    assert(!c.Tell(Menu::RaceSex, true)); // a new character
    assert(!c.Tell(Menu::Fader, false));
    assert(!c.Tell(Menu::RaceSex, false));
  }
  // A menu the game waits in, before or after the Loading Menu closes. It does
  // not cut the load itself short, and the screen does not come back after.
  for (Menu menu : { Menu::Main, Menu::RaceSex, Menu::MessageBox }) {
    Cover during, after;
    during.Tell(Menu::Loading, true);
    during.Tell(Menu::Fader, true);
    assert(during.Tell(menu, true));
    assert(!during.Tell(Menu::Loading, false));
    after.Tell(Menu::Loading, true);
    after.Tell(Menu::Fader, true);
    assert(after.Tell(Menu::Loading, false));
    assert(!after.Tell(menu, true));
    assert(!after.Tell(menu, false));
  }

  const std::string open = LoadingScreen::Script(true);
  const std::string closed = LoadingScreen::Script(false);
  assert(open != closed);
  assert(open.find('\n') == std::string::npos);
  assert(closed.find('\n') == std::string::npos);
  std::cout << open << "\n" << closed << "\n";
  return 0;
}
