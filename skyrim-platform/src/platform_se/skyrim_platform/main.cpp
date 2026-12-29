#include <NirnLabUIPlatformAPI/API.h>

#include "BookMenuRefusalApi.h"
#include "TomeReadApi.h"
#include "BrowserApi.h"
#include "BrowserApiNirnLab.h"
#include "CallNativeApi.h"
#include "ConsoleApi.h"
#include "DumpFunctions.h"
#include "EventHandler.h"
#include "EventManager.h"
#include "EventsApi.h"
#include "FlowManager.h"
#include "FridaHooks.h"
#include "GameAudioRoute.h"
#include "GameplayMenuUnpaused.h"
#include "MagicApi.h"
#include "NoBounty.h"
#include "InteractionLoadCancel.h"
#include "DoorFade.h"
#include "FurnitureLoadClear.h"
#include "PrecipitationOcclusion.h"
#include "PersonBases.h"
#include "PersonCombat.h"
#include "ShotAimApi.h"
#include "PickpocketPrompt.h"
#include "ProcessEndHook.h"
#include "GuideMark.h"
#include "SpeedMultHandler.h"
#include "Hooks.h"
#include "IPC.h"
#include "InputConverter.h"
#include "LoadTrace.h"
#include "MpClientPluginApi.h"
#include "PageHeldKeys.h"
#include "PagePresses.h"
#include "PapyrusTESModPlatform.h"
#include "Settings.h"
#include "SkyrimPlatform.h"
#include "TPOverlayService.h"
#include "TPRenderSystemD3D11.h"
#include "TextApi.h"
#include "TextsCollection.h"
#include <chrono>
#include <hooks/PagePointer.hpp>

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

void GetTextsToDraw(TextToDrawCallback callback)
{
  switch (TextApi::GetTextsVisibility()) {
    case TextApi::TextsVisibility::kInheritBrowser:
      if (!BrowserApi::IsVisible()) {
        // skip
        return;
      }
      // pass
      break;
    case TextApi::TextsVisibility::kOff:
      // skip
      return;
    case TextApi::TextsVisibility::kOn:
      // pass
      break;
    default:
      // unhandled value
      return;
  }

  auto text = &TextsCollection::GetSingleton();

  for (const auto& a : TextsCollection::GetSingleton().GetCreatedTexts()) {
    if (a.second.refrDirty) {
      continue;
    }
    callback(a.second);
  }
}

void UpdateDumpFunctions()
{
  auto pressed = [](int key) {
    return (GetAsyncKeyState(key) & 0x80000000) > 0;
  };
  const bool comb = pressed('9') && pressed('O') && pressed('L');
  static bool g_combWas = false;

  if (comb != g_combWas) {
    g_combWas = comb;
    if (comb)
      DumpFunctions::Run();
  }
}

void OnUpdate(IVM* vm, StackID stackId)
{
  UpdateDumpFunctions();
  MagicApi::CapturePlayerConcentration();

  g_nativeCallRequirements.stackId = stackId;
  g_nativeCallRequirements.vm = vm;
  SkyrimPlatform::GetSingleton()->PrepareWorker();
  SkyrimPlatform::GetSingleton()->Push([=](Napi::Env env) {
    SkyrimPlatform::GetSingleton()->JsTick(env, true);
    SkyrimPlatform::GetSingleton()->StopWorker();
  });
  SkyrimPlatform::GetSingleton()->StartWorker();
  g_nativeCallRequirements.gameThrQ->Update(Viet::Void());
  g_nativeCallRequirements.stackId = std::numeric_limits<StackID>::max();
  g_nativeCallRequirements.vm = nullptr;
}

void InitLog()
{
  auto path = logger::log_directory();
  if (!path) {
    stl::report_and_fail("Failed to find standard logging directory"sv);
  }

  *path /= "skyrim-platform.log"sv;

  const auto pathStr = path->string();

  auto sink =
    std::make_shared<spdlog::sinks::basic_file_sink_mt>(pathStr, true);

  auto log = std::make_shared<spdlog::logger>("global log", std::move(sink));

  auto settings = Settings::GetPlatformSettings();
  auto logLevel =
    settings->GetInteger("Debug", "LogLevel", spdlog::level::level_enum::info);

  log->set_level(logLevel);
  log->flush_on(logLevel);

  spdlog::set_default_logger(std::move(log));
  spdlog::set_pattern("[%H:%M:%S:%e] %v"s);

  logger::info(FMT_STRING("{} v{}"), Version::PROJECT, Version::NAME);
}

void InitCmd()
{
  auto settings = Settings::GetPlatformSettings();
  bool isCmd = settings->GetBool("Debug", "CMD", false);

  if (!isCmd) {
    return;
  }

  int offsetLeft = settings->GetInteger("Debug", "CmdOffsetLeft", 0);
  int offsetTop = settings->GetInteger("Debug", "CmdOffsetTop", 720);
  int width = settings->GetInteger("Debug", "CmdWidth", 1900);
  int height = settings->GetInteger("Debug", "CmdHeight", 317);
  bool isAlwaysOnTop = settings->GetBool("Debug", "CmdIsAlwaysOnTop", false);

  ConsoleApi::InitCmd(offsetLeft, offsetTop, width, height, isAlwaysOnTop);
}

extern "C" {
DLLEXPORT uint32_t SkyrimPlatform_IpcSubscribe_Impl(
  const char* systemName, IPC::MessageCallback callback, void* state)
{
  return IPC::Subscribe(systemName, callback, state);
}

DLLEXPORT void SkyrimPlatform_IpcUnsubscribe_Impl(uint32_t subscriptionId)
{
  return IPC::Unsubscribe(subscriptionId);
}

DLLEXPORT void SkyrimPlatform_IpcSend_Impl(const char* systemName,
                                           const uint8_t* data,
                                           uint32_t length)
{
  return IPC::Send(systemName, data, length);
}

DLLEXPORT bool SKSEAPI SKSEPlugin_Load_Impl(const SKSE::LoadInterface* skse)
{
  InitLog();

  InitCmd();

  logger::info("Loading plugin.");

  SKSE::Init(skse);
  // Thornswood #6200: measures the start up to the plugins' first tick
  // (LoadTrace.h).
  LoadTrace::Start();
  const auto audioRoute = GameAudioRoute::ApplyAtStartup();
  if (audioRoute == GameAudioRoute::Result::Applied) {
    logger::info("Applied the launcher's Skyrim audio output preference.");
  } else if (audioRoute == GameAudioRoute::Result::Unavailable) {
    logger::warn("Could not apply the launcher's Skyrim audio output preference.");
  }
  SKSE::AllocTrampoline(64);

  const auto papyrusInterface = SKSE::GetPapyrusInterface();
  if (!papyrusInterface) {
    logger::critical("QueryInterface failed for PapyrusInterface");
    return false;
  }

  papyrusInterface->Register(TESModPlatform::Register);

  const auto messagingInterface = SKSE::GetMessagingInterface();
  if (!messagingInterface) {
    logger::critical("QueryInterface failed for MessagingInterface");
    return false;
  }

  SKSE::GetMessagingInterface()->RegisterListener(
    [](SKSE::MessagingInterface::Message* a_msg) {
      LoadTrace::Mark(a_msg->type);
      EventHandler::HandleSKSEMessage(a_msg);
      BrowserApiNirnLab::GetInstance().HandleSkseMessage(a_msg);
      if (a_msg->type == SKSE::MessagingInterface::kDataLoaded)
        LoadTrace::StartupStep("data load handlers returned");
    });

  Hooks::Install();
  Frida::InstallHooks();
  // SKSE 2.2.6 loads plugins while obtaining WinMain's command line, before
  // MainUpdate or any UI job can execute. Install the whole checked hook set
  // here; DataLoaded is too late to assume those sites are quiescent (#6497).
  GameplayMenuUnpaused::Install();
  // Before any actor's AI runs, so no furniture load is ever left with a
  // freed listener, when an interaction ends (Thornswood #6884) or when the
  // actor's animation sets are cleared (Thornswood #8722).
  {
    const bool endInteraction = InteractionLoadCancel::Install();
    const bool clearSets = FurnitureLoadClear::Install();
    LoadTrace::MarkFurnitureProtection(endInteraction, clearSets);
  }
  // Before anything is drawn: the snow and rain pass runs only when snow or
  // rain can fall, so it never culls a whole cave from above and runs out
  // of the game's 512 draw groups (Thornswood #8967).
  PrecipitationOcclusion::Install();
  // Before any form is made or destroyed, so the engine can tell a person's
  // character from an NPC (Thornswood #8331, #8574).
  PersonBases::Install();
  // Before the HUD asks any actor for its line, so only a person's
  // character ever offers Pickpocket (Thornswood #8331).
  PickpocketPrompt::Install();
  // Before any door is pressed, so a door the server answers starts no fade
  // that only a teleport would end (Thornswood #8996).
  DoorFade::Install();
  // Before any actor's AI runs, so a person's character never starts
  // Skyrim's combat (Thornswood #8574).
  PersonCombat::Install();
  // Before any crime can happen, so none of them puts a Skyrim bounty on
  // anybody (Thornswood #10415).
  NoBounty::Install();
  // Before any weapon is fired, so an arrow the server's archer shoots flies
  // at whoever the server says (Thornswood #10192).
  ShotAimApi::Install();
  // Before any book can be read, so the scripts can keep the game from
  // opening a book whose words are the server's (Thornswood #8872).
  BookMenuRefusalApi::Install();
  // Before any book can be read, so the server rules on a spell tome before
  // the game teaches its spell and takes it (Thornswood #4618).
  TomeReadApi::Install();
  // After the C++ start-up list filled the actor value handler table, before
  // any actor exists, so a SpeedMult change moves the actor at once
  // (Thornswood #4663).
  SpeedMultHandler::Install();
  // Before any effect starts, so Clairvoyance points at the person's own map
  // mark, and only for its own caster (Thornswood #10549).
  GuideMark::Install();

  // init custom events first
  // and the rest at DataLoaded, to be safe
  EventManager::InitCustom();

  TESModPlatform::onPapyrusUpdate = OnUpdate;

  return true;
}
};

inline uint32_t GetCefModifiers_(uint16_t aVirtualKey)
{
  uint32_t modifiers = EVENTFLAG_NONE;

  if (GetAsyncKeyState(VK_MENU) & 0x8000) {
    modifiers |= EVENTFLAG_ALT_DOWN;
  }

  if (GetAsyncKeyState(VK_CONTROL) & 0x8000) {
    modifiers |= EVENTFLAG_CONTROL_DOWN;
  }

  if (GetAsyncKeyState(VK_SHIFT) & 0x8000) {
    modifiers |= EVENTFLAG_SHIFT_DOWN;
  }

  if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
    modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
  }

  if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) {
    modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
  }

  if (GetAsyncKeyState(VK_MBUTTON) & 0x8000) {
    modifiers |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
  }

  if (GetAsyncKeyState(VK_CAPITAL) & 1) {
    modifiers |= EVENTFLAG_CAPS_LOCK_ON;
  }

  if (GetAsyncKeyState(VK_NUMLOCK) & 1) {
    modifiers |= EVENTFLAG_NUM_LOCK_ON;
  }

  if (aVirtualKey) {
    if (aVirtualKey == VK_RCONTROL || aVirtualKey == VK_RMENU ||
        aVirtualKey == VK_RSHIFT) {
      modifiers |= EVENTFLAG_IS_RIGHT;
    } else if (aVirtualKey == VK_LCONTROL || aVirtualKey == VK_LMENU ||
               aVirtualKey == VK_LSHIFT) {
      modifiers |= EVENTFLAG_IS_LEFT;
    } else if (aVirtualKey >= VK_NUMPAD0 && aVirtualKey <= VK_DIVIDE) {
      modifiers |= EVENTFLAG_IS_KEY_PAD;
    }
  }

  return modifiers;
}

class MyInputListener : public IInputListener
{
public:
  bool IsBrowserFocused() { return CEFUtils::DInputHook::ChromeFocus(); }

  MyInputListener()
  {
    pCursorX = &RE::MenuScreenData::GetSingleton()->mousePos.x;
    pCursorY = &RE::MenuScreenData::GetSingleton()->mousePos.y;
    // A frame draws the arrow where the game has the cursor in that frame.
    static CEFUtils::DX11RenderHandler::CursorPlace place{ pCursorX,
                                                           pCursorY };
    CEFUtils::DX11RenderHandler::GameCursor() = &place;
  }

  void Init(std::shared_ptr<OverlayService> service_,
            std::shared_ptr<InputConverter> conv_)
  {
    service = service_;
    conv = conv_;
  }

  void InjectChar(uint8_t code)
  {
    if (auto app = service->GetMyChromiumApp()) {
      int virtualKeyCode = VscToVk(code);
      int scan = code;
      auto capitalizeLetters = GetCefModifiers_(virtualKeyCode) &
        (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CAPS_LOCK_ON);
      auto ch = conv->VkCodeToChar(virtualKeyCode, capitalizeLetters);
      if (ch)
        app->InjectKey(cef_key_event_type_t::KEYEVENT_CHAR,
                       GetCefModifiers_(virtualKeyCode), ch, scan);
    }
  }

  void InjectKey(uint8_t code, bool down)
  {
    if (auto app = service->GetMyChromiumApp()) {
      int virtualKeyCode = VscToVk(code);
      int scan = code;
      app->InjectKey(down ? cef_key_event_type_t::KEYEVENT_KEYDOWN
                          : cef_key_event_type_t::KEYEVENT_KEYUP,
                     GetCefModifiers_(virtualKeyCode), virtualKeyCode, scan);
    }
  }

  int VscToVk(int code)
  {
    if (code == 200)
      return VK_UP;
    if (code == 203)
      return VK_LEFT;
    if (code == 205)
      return VK_RIGHT;
    if (code == 208)
      return VK_DOWN;
    return MapVirtualKeyA(code, MAPVK_VSC_TO_VK);
  }

  void OnKeyStateChange(uint8_t code, bool down) noexcept override
  {
    /*
      THORNSWOOD PATCH (Thornswood #1920). This used to return here whenever
      the browser did not have focus, key ups included, so a key the page was
      told went down and that came up after a panel gave the keyboard back
      stayed held in the page, and OnUpdate repeated its character on every
      read for the rest of the session. PageHeldKeys (platform_lib, with its
      own unit test) says what the page is handed: everything while it has
      the keyboard, and otherwise only the key up for a key it holds.
    */
    const bool focused = IsBrowserFocused();
    const int virtualKeyCode = VscToVk(code);
    const bool toPage = pageKeys.Change(static_cast<uint32_t>(virtualKeyCode),
                                        down, focused, clock());
    if (!focused) {
      if (toPage)
        InjectKey(code, false);
      return;
    }

    // Switch layout if need
    bool switchLayoutDown = ((GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
                             (GetAsyncKeyState(VK_MENU) & 0x8000)) ||
      (GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
        (GetAsyncKeyState(VK_CONTROL) & 0x8000);
    if (switchLayoutDownWas != switchLayoutDown) {
      switchLayoutDownWas = switchLayoutDown;
      if (switchLayoutDown) {
        conv->SwitchLayout();
      }
    }

    if (auto app = service->GetMyChromiumApp()) {
      InjectKey(code, down);

      if (down) {
        InjectChar(code);
      }
    }
  }

  void OnMouseWheel(int32_t delta) noexcept override
  {
    if (!IsBrowserFocused())
      return;
    const auto at = Cursor();
    if (at.shown)
      if (auto app = service->GetMyChromiumApp()) {
        app->InjectMouseWheel(at.x, at.y, delta, MouseModifiers());
      }
  }

  // The mouse moved. The game's cursor has not yet: it adds this motion to
  // its own after this read, and OnUpdate hands the page where it then is.
  void OnMouseMove(float deltaX, float deltaY) noexcept override
  {
    if (!CEFUtils::PagePointer::Start().Ours()) {
      auto ui = RE::UI::GetSingleton();
      if (click.held && ui && !ui->IsMenuOpen(RE::CursorMenu::MENU_NAME))
        ++click.movesDropped;
      return;
    }

    const auto at = Cursor();
    if (at.shown)
      if (auto app = service->GetMyChromiumApp()) {
        // The page's focus too: nothing else hands it over before the game
        // first reads the mouse (Thornswood #10410).
        app->RunTasks();
        SendMouseMove(*app, at);
      }
  }

  void OnMouseStateChange(MouseButton mouseButton, bool down) noexcept override
  {
    if (!IsBrowserFocused()) {
      if (click.held && mouseButton == MouseButton::Left && !down) {
        spdlog::info("browser mouse: left up not sent, the page let go of "
                     "the focus between the down and the up ({} ms)",
                     click.Ms());
        click.held = false;
      }
      return;
    }
    // Thornswood #7481: a press goes to the page only where its cursor was
    // drawn, and its up only with its down (PagePresses.h).
    if (!presses.Press(static_cast<size_t>(mouseButton), down,
                       CEFUtils::DX11RenderHandler::CursorDrawn())) {
      if (mouseButton == MouseButton::Left)
        LogLeftWithheld(down);
      return;
    }
    if (mouseButton == MouseButton::Left)
      LogLeftButton(down);
    // A button the page was handed comes up in it wherever it is let go.
    const auto at = Cursor();
    if (at.shown || !down)
      if (auto app = service->GetMyChromiumApp()) {
        cef_mouse_button_type_t btn;
        switch (mouseButton) {
          case MouseButton::Left:
            btn = cef_mouse_button_type_t::MBT_LEFT;
            break;
          case MouseButton::Middle:
            btn = cef_mouse_button_type_t::MBT_MIDDLE;
            break;
          case MouseButton::Right:
            btn = cef_mouse_button_type_t::MBT_RIGHT;
            break;
        }
        app->InjectMouseButton(at.x, at.y, btn, !down, MouseModifiers());
      }
  }

  void OnMouseCaptureLost() noexcept override
  {
    click.held = false;
    presses = {};
    if (auto app = service->GetMyChromiumApp())
      app->CancelMouseCapture();
  }

  void OnUpdate(bool usableMouse) noexcept override
  {
    auto ui = RE::UI::GetSingleton();
    if (!ui)
      return;

    const bool cursorMenu = ui->IsMenuOpen(RE::CursorMenu::MENU_NAME);
    // A keyboard poll or a mouse read discarded out of focus must not
    // retire the window cursor before the device can take a click (#7763).
    if (cursorMenu && usableMouse)
      HandOverStartCursor();

    if (CEFUtils::PagePointer::Start().Ours()) {
      // Thornswood #10410: the page's cursor is the Windows pointer until the
      // Cursor Menu is up, and the render handler draws it there.
    } else if (!cursorMenu) {
      moveSent = {};
      if (auto app = service->GetMyChromiumApp()) {
        app->InjectMouseMove(-1.f, -1.f, GetCefModifiers_(0), false);
      }
    } else if (pCursorX && pCursorY) {
      // Thornswood #7481: the page's cursor is drawn where the game's menu
      // cursor is from the frame the Cursor Menu is up, not from the first
      // move after it, since a press lands there either way.
      if (auto app = service->GetMyChromiumApp()) {
        app->PlaceCursor(*pCursorX, *pCursorY);
        // Once a frame, when the cursor is somewhere new. A move used to go
        // out as the device was read, with the place from before that motion,
        // so when the hand stopped the page had the cursor one step short of
        // where it was drawn, and lit the button beside the one under it.
        const auto at = Cursor();
        if (!moveSent.shown || at.x != moveSent.x || at.y != moveSent.y ||
            moveSentFocused != IsBrowserFocused())
          SendMouseMove(*app, at);
      }
    }
    if (auto app = service->GetMyChromiumApp())
      app->RunTasks();

    // Repeat the character until the key isn't released, and only while the
    // page has the keyboard (Thornswood #1920, PageHeldKeys), as fast as
    // Windows is set to repeat keys and not once a frame.
    const bool focused = IsBrowserFocused();
    const clock_t now = clock();
    for (int i = 0; i < 256; ++i) {
      if (pageKeys.Repeats(i, focused, now, keyDelay, keyEvery)) {
        if (i == VK_BACK || i == VK_RIGHT || i == VK_LEFT) {
          InjectKey(MapVirtualKeyA(i, MAPVK_VK_TO_VSC), true);
          InjectKey(MapVirtualKeyA(i, MAPVK_VK_TO_VSC), false);
        } else {
          InjectChar(MapVirtualKeyA(i, MAPVK_VK_TO_VSC));
        }
      }
    }
  }

private:
  // Where the page's cursor is: the Windows pointer over the page shown at
  // start until the game's Cursor Menu is up (StartCursor.h, Thornswood
  // #10410), and the game's menu cursor from then on.
  StartCursor::Place Cursor() const
  {
    if (CEFUtils::PagePointer::Start().Ours())
      return CEFUtils::PagePointer::Now();
    if (!pCursorX || !pCursorY)
      return {};
    return { true, *pCursorX, *pCursorY };
  }

  // Thornswood #10410: the game has a cursor now. It is put where the page's
  // is, so nothing jumps, and the page follows the game's from here on. A
  // pointer outside the window leaves the game's where the game put it.
  void HandOverStartCursor()
  {
    if (!CEFUtils::PagePointer::Start().Ours())
      return;
    const auto at = CEFUtils::PagePointer::Now();
    if (at.shown && pCursorX && pCursorY) {
      *pCursorX = at.x;
      *pCursorY = at.y;
      CEFUtils::DInputHook::SkipMouseMotion();
    }
    // Placed before it is handed over, so no frame between the two draws the
    // place the game's cursor had before.
    if (auto app = service->GetMyChromiumApp(); app && pCursorX && pCursorY)
      app->PlaceCursor(*pCursorX, *pCursorY);
    CEFUtils::PagePointer::Start().HandOver();
    // TEMPORARY Thornswood #10410: where the cursor is as menus open
    spdlog::info("cursor, handed to the game: at {:.0f},{:.0f}{}",
                 pCursorX ? *pCursorX : -1.f, pCursorY ? *pCursorY : -1.f,
                 at.shown ? "" : ", the pointer was outside the window");
    // END TEMPORARY Thornswood #10410
  }

  // The keys held down, and the buttons the page has been told are down: a
  // drag is moves that say so, and Windows' own state can be a read ahead of
  // or behind what the page was handed.
  uint32_t MouseModifiers() const
  {
    uint32_t modifiers = GetCefModifiers_(0) &
      ~(EVENTFLAG_LEFT_MOUSE_BUTTON | EVENTFLAG_MIDDLE_MOUSE_BUTTON |
        EVENTFLAG_RIGHT_MOUSE_BUTTON);
    if (presses.PageHolds(static_cast<size_t>(MouseButton::Left)))
      modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
    if (presses.PageHolds(static_cast<size_t>(MouseButton::Middle)))
      modifiers |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
    if (presses.PageHolds(static_cast<size_t>(MouseButton::Right)))
      modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
    return modifiers;
  }

  void SendMouseMove(CEFUtils::MyChromiumApp& app,
                     const StartCursor::Place& at)
  {
    const bool focused = IsBrowserFocused();
    const uint32_t modifiers = MouseModifiers();
    app.InjectMouseMove(at.x, at.y, modifiers, focused);
    moveSent = at;
    moveSentFocused = focused;
    if (!click.held)
      return;
    if (!focused)
      ++click.movesDropped;
    else if (modifiers & EVENTFLAG_LEFT_MOUSE_BUTTON)
      ++click.movesWithButton;
    else
      ++click.movesWithoutButton;
  }

  // Windows' own setting: the wait before a held key repeats, 250 to 1000 ms,
  // and then 2.5 to 30 times a second.
  static clock_t KeyDelay()
  {
    int steps = 1;
    SystemParametersInfoA(SPI_GETKEYBOARDDELAY, 0, &steps, 0);
    return CLOCKS_PER_SEC / 4 * (steps + 1);
  }

  static clock_t KeyEvery()
  {
    DWORD speed = 31;
    SystemParametersInfoA(SPI_GETKEYBOARDSPEED, 0, &speed, 0);
    return static_cast<clock_t>(CLOCKS_PER_SEC / (2.5 + 27.5 * speed / 31));
  }

  /*
    THORNSWOOD #6713 measurement. Somebody found the help panel's buttons
    hard to click and could not move the Settings slider, and no log says
    what reached the page. A click on a page button needs its down and its
    up on the same element, and a slider drag needs the moves between them
    to carry the left button flag. So each left down and up sent to the page
    is written once, where it was sent and whether the Cursor Menu was up,
    and the up says how many moves went to the page in between, how many of
    them carried the button, and how many were never sent because the Cursor
    Menu was down or the page had let go of the focus.
  */
  struct LeftClick
  {
    bool held = false;
    std::chrono::steady_clock::time_point downAt;
    int downX = 0;
    int downY = 0;
    int movesWithButton = 0;
    int movesWithoutButton = 0;
    int movesDropped = 0;

    long long Ms() const
    {
      return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - downAt)
        .count();
    }
  };

  // TEMPORARY Thornswood #10723: each click, until the menu clicks are seen in the game
  void LogLeftButton(bool down)
  {
    auto ui = RE::UI::GetSingleton();
    const bool cursorMenu =
      ui && ui->IsMenuOpen(RE::CursorMenu::MENU_NAME);
    const auto at = Cursor();
    const int x = static_cast<int>(at.x);
    const int y = static_cast<int>(at.y);
    if (down) {
      click = LeftClick();
      click.held = true;
      click.downAt = std::chrono::steady_clock::now();
      click.downX = x;
      click.downY = y;
      spdlog::info("browser mouse: left down at {},{}, Cursor Menu {}", x, y,
                   cursorMenu ? "open" : "closed");
      return;
    }
    if (!click.held) {
      spdlog::info("browser mouse: left up at {},{} with no down sent "
                   "before it, Cursor Menu {}",
                   x, y, cursorMenu ? "open" : "closed");
      return;
    }
    spdlog::info("browser mouse: left up at {},{}, {} ms after the down at "
                 "{},{}; moves sent {} with the button, {} without, {} not "
                 "sent; Cursor Menu {}",
                 x, y, click.Ms(), click.downX, click.downY,
                 click.movesWithButton, click.movesWithoutButton,
                 click.movesDropped, cursorMenu ? "open" : "closed");
    click.held = false;
  }

  // Thornswood #7481: a left press the page was not handed, because no
  // cursor was drawn on the frame before it went down.
  void LogLeftWithheld(bool down)
  {
    auto ui = RE::UI::GetSingleton();
    const bool cursorMenu =
      ui && ui->IsMenuOpen(RE::CursorMenu::MENU_NAME);
    const auto at = Cursor();
    const int x = static_cast<int>(at.x);
    const int y = static_cast<int>(at.y);
    if (down) {
      spdlog::info("browser mouse: left down at {},{} not sent, no cursor "
                   "was drawn on the frame before it; Cursor Menu {}",
                   x, y, cursorMenu ? "open" : "closed");
    } else {
      spdlog::info("browser mouse: left up at {},{} not sent, the page was "
                   "not handed its down; Cursor Menu {}",
                   x, y, cursorMenu ? "open" : "closed");
    }
  }
  // END TEMPORARY Thornswood #10723

  std::shared_ptr<OverlayService> service;
  std::shared_ptr<InputConverter> conv;
  PageHeldKeys pageKeys;
  PagePresses presses;
  float* pCursorX = nullptr;
  float* pCursorY = nullptr;
  // The last move the page was sent, and whether it had the focus then.
  StartCursor::Place moveSent;
  bool moveSentFocused = false;
  const clock_t keyDelay = KeyDelay();
  const clock_t keyEvery = KeyEvery();
  bool switchLayoutDownWas = false;
  LeftClick click;
};

class SkyrimPlatformApp : public CEFUtils::SKSEPluginBase
{
public:
  static SkyrimPlatformApp& GetInstance()
  {
    static SkyrimPlatformApp g_inst;
    return g_inst;
  }

  void* GetMainAddress() const override
  {
    REL::Relocation<void*> winMain{ Offsets::WinMain };
    return winMain.get();
  }

  bool Attach() override { return true; }

  bool Detach() override
  {
    FlowManager::CloseProcess(L"SkyrimSE.exe");
    FlowManager::CloseProcess(L"SkyrimPlatformCEF.exe.hidden");
    return true;
  }

  // Thornswood #7686, #8957: the game's process is ending, however it was
  // quit, and RakNet's threads still run, so the server is told now rather
  // than left to time the game out. Runs inside ExitProcess or
  // TerminateProcess, so nothing may throw out of it.
  static void SayGoodbyeAtProcessEnd(const char* how) noexcept
  {
    try {
      MpClientPluginApi::CloseAtGameEnd(how);
    } catch (const std::exception& e) {
      spdlog::error("game end ({}): could not close the connection to the "
                    "game server: {}",
                    how, e.what());
    } catch (...) {
      spdlog::error("game end ({}): could not close the connection to the "
                    "game server",
                    how);
    }
  }

  bool BeginMain() override
  {
    if (ProcessEndHook::Install(&SayGoodbyeAtProcessEnd)) {
      spdlog::info("game end: the goodbye to the game server is said when "
                   "the process ends (ExitProcess, TerminateProcess)");
    } else {
      spdlog::error("game end: could not hook ExitProcess and "
                    "TerminateProcess ({}), so quitting from Skyrim leaves "
                    "the server to time the game out",
                    ProcessEndHook::Why());
    }

    inputConverter = std::make_shared<InputConverter>();
    myInputListener = std::make_shared<MyInputListener>();

    CEFUtils::D3D11Hook::Install();
    CEFUtils::DInputHook::Install(myInputListener);
    CEFUtils::WindowsHook::Install();
    // Thornswood #10410: the presses over the page shown at start, until the
    // game reads the mouse itself. 0 lets the game's own procedure run.
    CEFUtils::WindowsHook::Get().SetCallback(
      [](HWND, UINT message, WPARAM wParam, LPARAM) -> LRESULT {
        CEFUtils::DInputHook::OnWindowMessage(message, wParam);
        return 0;
      });

    CEFUtils::DInputHook::Get().SetToggleKeys({ VK_F6 });
    CEFUtils::DInputHook::Get().SetEnabled(true);

    class ProcessMessageListenerImpl : public ProcessMessageListener
    {
    public:
      void OnProcessMessage(
        const std::string& name,
        const CefRefPtr<CefListValue>& arguments_) noexcept override
      {
        try {
          HandleMessage(name, arguments_);
        } catch (const std::exception&) {
          auto exception = std::current_exception();
          SkyrimPlatform::GetSingleton()->AddTickTask(
            [exception = std::move(exception)](Napi::Env) {
              std::rethrow_exception(exception);
            });
        }
      }

    private:
      void HandleMessage(const std::string& name,
                         const CefRefPtr<CefListValue>& arguments_)
      {
        auto arguments = arguments_->Copy();
        SkyrimPlatform::GetSingleton()->AddTickTask(
          [name, arguments](Napi::Env env) {
            auto length = static_cast<uint32_t>(arguments->GetSize());
            auto argumentsArray = Napi::Array::New(env, length);
            for (uint32_t i = 0; i < length; ++i) {
              argumentsArray.Set(
                i, CefValueToJsValue(env, arguments->GetValue(i)));
            }

            auto browserMessageEvent = Napi::Object::New(env);
            browserMessageEvent.Set("arguments", argumentsArray);
            EventsApi::SendEvent("browserMessage", { browserMessageEvent });
          });
      }

      static Napi::Value CefValueToJsValue(Napi::Env env,
                                           const CefRefPtr<CefValue>& cefValue)
      {
        switch (cefValue->GetType()) {
          case VTYPE_NULL:
            return env.Null();
          case VTYPE_BOOL:
            return Napi::Boolean::New(env, cefValue->GetBool());
          case VTYPE_INT:
            return Napi::Number::New(env, cefValue->GetInt());
          case VTYPE_DOUBLE:
            return Napi::Number::New(env, cefValue->GetDouble());
          case VTYPE_STRING:
            return Napi::String::New(env, cefValue->GetString().ToString());
          case VTYPE_DICTIONARY: {
            auto dict = cefValue->GetDictionary();
            auto result = Napi::Object::New(env);
            CefDictionaryValue::KeyList keyList;
            dict->GetKeys(keyList);
            for (const std::string& key : keyList) {
              auto cefValue = dict->GetValue(key);
              auto jsValue = CefValueToJsValue(env, cefValue);
              result.Set(key, jsValue);
            }
            return result;
          }
          case VTYPE_LIST: {
            auto list = cefValue->GetList();
            auto length = static_cast<int>(list->GetSize());
            auto result = Napi::Array::New(env, length);
            for (int i = 0; i < length; ++i) {
              auto cefValue = list->GetValue(i);
              auto jsValue = CefValueToJsValue(env, cefValue);
              result.Set(i, jsValue);
            }
            return result;
          }
          case VTYPE_BINARY:
          case VTYPE_INVALID:
            return env.Undefined();
        }
        return env.Undefined();
      }
    };

    auto onProcessMessage = std::make_shared<ProcessMessageListenerImpl>();

    ObtainTextsToDrawFunction obtainTextsToDraw = GetTextsToDraw;

    // NB: overlayService is related to the tilted browser backend.
    // Even so, it's currently used to render texts even if nirnlab is selected
    overlayService =
      std::make_shared<OverlayService>(onProcessMessage, obtainTextsToDraw);

    myInputListener->Init(overlayService, inputConverter);

    renderSystem = std::make_shared<RenderSystemD3D11>(*overlayService);

    auto manager = RE::BSRenderManager::GetSingleton();
    if (!manager) {
      logger::critical("Failed to retrieve BSRenderManager");
    }

    renderSystem->m_pSwapChain =
      reinterpret_cast<IDXGISwapChain*>(manager->swapChain);

    return true;
  }

  bool EndMain() override
  {
    // The goodbye to the game server is not said here: the game ends its
    // process without its WinMain returning, so this is never reached on a
    // quit (Thornswood #8957). ProcessEndHook, installed in BeginMain, says
    // it.
    renderSystem.reset();
    overlayService.reset();
    return true;
  }

  void Update() override {}

  std::shared_ptr<OverlayService> overlayService;
  std::shared_ptr<RenderSystemD3D11> renderSystem;
  std::shared_ptr<MyInputListener> myInputListener;
  std::shared_ptr<InputConverter> inputConverter;
};

DEFINE_DLL_ENTRY_INITIALIZER(SkyrimPlatformApp);
