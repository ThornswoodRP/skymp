#include <NirnLabUIPlatformAPI/API.h>

#include "BrowserApiTilted.h"
#include "CameraApi.h"
#include "EventHandler.h"
#include "NullPointerException.h"
#include "PageFocusMenu.h"
#include "TPOverlayService.h"
#include <hooks/PagePointer.hpp>
#include <ui/LoadingScreen.h>

namespace {

// Thornswood #6215: the page's focus is PageFocusMenu, open while the page
// holds focus, and the game's own cursor rule follows it (PageFocusMenu.h).
// Queued, not done: the game opens or closes it on its next UI pass, in the
// order asked, so a raise and a lower in one frame end where the last one
// left them.
void QueueFocusMenu(bool open)
{
  auto msgQ = RE::UIMessageQueue::GetSingleton();
  if (!msgQ) {
    spdlog::error("browser: no UI message queue for the page's focus menu");
    return;
  }
  msgQ->AddMessage(
    PageFocusMenu::MENU_NAME,
    open ? RE::UI_MESSAGE_TYPE::kShow : RE::UI_MESSAGE_TYPE::kHide, nullptr);
}

// Whether the focus menu is registered with the game's UI yet (WatchMenus,
// at kDataLoaded). Focus asked for before that is queued once it is.
std::atomic<bool> g_focusMenuRegistered = false;

// Thornswood #6200: where the cursor comes up when the page takes focus. On
// 16 Nov 2026 the page's first mouse move was at 3429,0 of a 3440x1440
// window, 0.7 s after the focus was taken, and on 15 Nov at 3399,0: the top
// edge, a few pixels from the right corner. The cursor is drawn at the game's
// own menu cursor (MenuScreenData::mousePos, main.cpp), so this says where
// that is, whether the Cursor Menu is up, and where the Windows pointer is,
// at the moments that decide it. Measurement only: nothing here moves either.
void LogCursor(const char* when)
{
  auto ui = RE::UI::GetSingleton();
  const bool cursorMenu = ui && ui->IsMenuOpen(RE::CursorMenu::MENU_NAME);
  auto data = RE::MenuScreenData::GetSingleton();
  const float x = data ? data->mousePos.x : -1.f;
  const float y = data ? data->mousePos.y : -1.f;
  POINT p{};
  HWND front = GetForegroundWindow();
  const bool pointer = GetCursorPos(&p) && front && ScreenToClient(front, &p);
  RECT r{};
  const bool size = front && GetClientRect(front, &r);
  spdlog::info("cursor, {}: the game's menu cursor at {:.0f},{:.0f}, Cursor "
               "Menu {}, the Windows pointer at {},{} of the window in "
               "front{} ({}x{})",
               when, x, y, cursorMenu ? "open" : "closed", pointer ? p.x : -1,
               pointer ? p.y : -1, pointer ? "" : " (unknown)",
               size ? r.right - r.left : -1, size ? r.bottom - r.top : -1);
}

inline CEFUtils::MyChromiumApp& GetApp()
{
  auto overlayService = OverlayService::GetInstance();
  if (!overlayService) {
    throw NullPointerException("overlayService");
  }

  auto app = overlayService->GetMyChromiumApp();
  if (!app) {
    throw NullPointerException("app");
  }

  return *app;
}
}

Napi::Value BrowserApiTilted::SetVisible(const Napi::CallbackInfo& info)
{
  bool& v = CEFUtils::DX11RenderHandler::Visible();
  v = NapiHelper::ExtractBoolean(info[0], "visible");
  return info.Env().Undefined();
}

Napi::Value BrowserApiTilted::IsVisibleJS(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), IsVisible());
}

bool BrowserApiTilted::IsVisible()
{
  return CEFUtils::DX11RenderHandler::Visible();
}

namespace {
void SetFocusedImpl(bool newFocus)
{
  bool& v = CEFUtils::DInputHook::ChromeFocus();
  if (v == newFocus) {
    return;
  }
  v = newFocus;
  spdlog::info("browser: focus {}{}", newFocus ? "taken" : "let go",
               g_focusMenuRegistered ? ""
                                     : ", the focus menu follows once the "
                                       "game's data has loaded");
  if (g_focusMenuRegistered) {
    QueueFocusMenu(newFocus);
  }
  if (newFocus) {
    LogCursor("focus taken");
  }
}
}

Napi::Value BrowserApiTilted::SetFocused(const Napi::CallbackInfo& info)
{
  SetFocusedImpl(NapiHelper::ExtractBoolean(info[0], "focused"));
  return info.Env().Undefined();
}

void BrowserApiTilted::ShowAtStart()
{
  // Thornswood #10410: shown, focused, and with a cursor of its own. The
  // game has none to give before its data has loaded, 7 s and more after the
  // page is on the screen, so until then the page's is the Windows pointer
  // (StartCursor.h) and its presses come from the window's messages
  // (DInputHook::OnWindowMessage). On 31 Oct 2026 the page was focused here
  // without one, and a click landed unseen at the middle of the screen
  // (Thornswood #5140); a press now goes only where a cursor was drawn
  // (PagePresses.h). WatchMenus opens the focus menu for this focus at the
  // data load, and the plugin that shows the choice keeps or lowers it.
  CEFUtils::PagePointer::Start().Begin();
  CEFUtils::DX11RenderHandler::Visible() = true;
  SetFocusedImpl(true);
}

namespace {
// Thornswood: the Loading Menu reaches the page from the moment the game's
// data has loaded, whether or not a plugin listens for menuOpen or
// menuClose. EventHandler's own MenuOpenCloseEvent sink is only added once a
// plugin subscribes to one of them. The Cursor Menu is the game's to show and
// hide (PageFocusMenu.h, Thornswood #6215); nothing here answers its events,
// they are only logged with where the cursor is (Thornswood #6200).
class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
{
public:
  RE::BSEventNotifyControl ProcessEvent(
    const RE::MenuOpenCloseEvent* event,
    RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
  {
    if (!event) {
      return RE::BSEventNotifyControl::kContinue;
    }
    if (event->menuName == RE::LoadingMenu::MENU_NAME) {
      spdlog::info(event->opening
                     ? "Loading Menu opened, the page is drawn over it"
                     : "Loading Menu closed");
      TellCover(LoadingScreen::Cover::Menu::Loading, event->opening);
    } else if (event->menuName == RE::FaderMenu::MENU_NAME) {
      CEFUtils::DX11RenderHandler::Fading() = event->opening;
      TellCover(LoadingScreen::Cover::Menu::Fader, event->opening);
    } else if (event->menuName == RE::MainMenu::MENU_NAME) {
      TellCover(LoadingScreen::Cover::Menu::Main, event->opening);
    } else if (event->menuName == RE::RaceSexMenu::MENU_NAME) {
      TellCover(LoadingScreen::Cover::Menu::RaceSex, event->opening);
    } else if (event->menuName == RE::MessageBoxMenu::MENU_NAME) {
      TellCover(LoadingScreen::Cover::Menu::MessageBox, event->opening);
    }
    if (event->menuName == RE::LoadingMenu::MENU_NAME && event->opening) {
      CameraApi::ClearLoadedObservation(false);
    } else if (event->menuName == RE::CursorMenu::MENU_NAME) {
      LogCursor(event->opening ? "Cursor Menu opening"
                               : "Cursor Menu closing");
    } else if (event->menuName == RE::MainMenu::MENU_NAME ||
               event->menuName == RE::JournalMenu::MENU_NAME ||
               event->menuName == RE::FaderMenu::MENU_NAME) {
      // Thornswood #6885: after Quit to Main Menu from the Esc menu the
      // plugins' 'update' stops, and with it every line they write, so the
      // platform says itself which of the menus around a quit came and went.
      auto ui = RE::UI::GetSingleton();
      spdlog::info("{} {}, the game's pause count {}", event->menuName.c_str(),
                   event->opening ? "opened" : "closed",
                   ui ? static_cast<int>(ui->numPausesGame) : -1);
      // The paused title may never deliver the normal Papyrus menu event.
      if (event->opening && event->menuName == RE::MainMenu::MENU_NAME) {
        EventHandler::SendSimpleEventOnTick("mainMenuOpened");
        CameraApi::ClearRoomCamera(false);
        CameraApi::ClearCharacterPortrait(false);
        CameraApi::ClearLoadedObservation(false);
        CameraApi::ClearPlacement();
      }
    }
    return RE::BSEventNotifyControl::kContinue;
  }

private:
  void TellCover(LoadingScreen::Cover::Menu menu, bool opening)
  {
    const bool up = cover.Tell(menu, opening);
    if (up != CEFUtils::DX11RenderHandler::Loading()) {
      BrowserApiTilted::OnLoadingScreen(up);
    }
  }

  LoadingScreen::Cover cover;
};

MenuSink g_menuSink;
bool g_watchingMenus = false;
}

void BrowserApiTilted::WatchMenus()
{
  if (g_watchingMenus) {
    return;
  }
  auto ui = RE::UI::GetSingleton();
  if (!ui) {
    spdlog::error("browser: no UI to watch the Loading Menu on or to give "
                  "the page's focus menu to");
    return;
  }
  // The same source EventHandler's sink is added to (EventUtils.h).
  RE::BSTEventSource<RE::MenuOpenCloseEvent>* source = ui;
  source->AddEventSink(&g_menuSink);
  g_watchingMenus = true;

  ui->Register(PageFocusMenu::MENU_NAME, PageFocusMenu::Create);
  g_focusMenuRegistered = true;
  const bool focus = CEFUtils::DInputHook::ChromeFocus();
  spdlog::info("browser: watching the Loading Menu; the page's focus menu "
               "is registered{}",
               focus ? " and opened for the focus already taken" : "");
  if (focus) {
    QueueFocusMenu(true);
  }
  LogCursor("game data loaded");

  // Thornswood #6200. The mouse's motion made while the data loaded waits in
  // the device until the game reads it again, and would move the game's
  // cursor by all of it at once (DInputHook.cpp says how that was measured).
  // The game had no cursor while it was made, and the page's own has moved by
  // it already (StartCursor.h), so the next read moves nothing.
  CEFUtils::DInputHook::ForgetMouseMotion();
}

void BrowserApiTilted::OnLoadingScreen(bool up)
{
  // Thornswood #3130: called from WatchMenus' sink, on the game's thread, as
  // the game's own menus open and close. The plugins hear of a load only
  // after it (LoadingScreen.h). The page is drawn while the loading screen is
  // up, and told.
  CEFUtils::DX11RenderHandler::Loading() = up;
  spdlog::info("the page's loading screen is {}", up ? "up" : "down");
  auto overlayService = OverlayService::GetInstance();
  if (!overlayService) {
    return;
  }
  auto app = overlayService->GetMyChromiumApp();
  if (!app) {
    return;
  }
  app->ExecuteJavaScript(LoadingScreen::Script(up));
}

bool BrowserApiTilted::HasInputFocus()
{
  return CEFUtils::DInputHook::ChromeFocus();
}

Napi::Value BrowserApiTilted::IsFocused(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), HasInputFocus());
}

Napi::Value BrowserApiTilted::LoadUrl(const Napi::CallbackInfo& info)
{
  auto str = NapiHelper::ExtractString(info[0], "url");
  return Napi::Boolean::New(info.Env(), GetApp().LoadUrl(str.data()));
}

Napi::Value BrowserApiTilted::ExecuteJavaScript(const Napi::CallbackInfo& info)
{
  auto str = NapiHelper::ExtractString(info[0], "src");
  GetApp().ExecuteJavaScript(str);
  return info.Env().Undefined();
}
