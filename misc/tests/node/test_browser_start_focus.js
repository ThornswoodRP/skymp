'use strict';
// Thornswood: the browser is shown and focused at start, with a cursor of its
// own until the game has one (#10410); from the moment the game's data has
// loaded the Loading Menu reaches the page and the page's focus menu is
// registered (#6215 replaced CursorFocus with it).
//
// 31 Oct 2026, dev 20261031-143003-dev: ShowAtStart focused the page fifteen
// seconds before the game's data loaded, with nothing to give it a cursor. No
// cursor was drawn, no mouse move reached the page, and a click landed at the
// middle of the screen (1720,720 of 3440x1440, the game's untouched cursor
// position), where it picked the character drawn there (#5140). So it was
// shown without the focus, and the choice stood for 7 to 10 seconds with no
// cursor and took no click (#10410, 24 Dec 2026). Now the page has the focus
// and the Windows pointer as its cursor, and the first time the game's Cursor
// Menu is up the game's cursor is put there. These checks read the sources,
// since the functions need the game; StartCursorTest.cpp runs the rules.
const fs = require('node:fs'), path = require('node:path');
const dir = path.join(__dirname, '../../../skyrim-platform/src/platform_se/skyrim_platform');
const read = (f) => fs.readFileSync(path.join(dir, f), 'utf8');
let failed = 0;
function check(name, ok) {
  console.log((ok ? 'PASS ' : 'FAIL ') + name);
  if (!ok) failed++;
}
// The body of a function, from its opening brace to the matching close.
function body(src, signature) {
  const at = src.indexOf(signature);
  if (at < 0) return null;
  const open = src.indexOf('{', at);
  let depth = 0;
  for (let i = open; i < src.length; i++) {
    if (src[i] === '{') depth++;
    else if (src[i] === '}' && --depth === 0) return src.slice(open, i + 1);
  }
  return null;
}
const code = (s) => s.replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '');

const tilted = read('BrowserApiTilted.cpp');
const show = body(tilted, 'void BrowserApiTilted::ShowAtStart()');
check('Tilted ShowAtStart exists', !!show);
check('Tilted ShowAtStart shows the page', !!show && /Visible\(\)\s*=\s*true/.test(code(show)));
check('Tilted ShowAtStart focuses it', !!show && /SetFocusedImpl\(true\)/.test(code(show)));
check('  with a cursor of its own from before the focus',
      !!show && /PagePointer::Start\(\)\.Begin\(\);[\s\S]*SetFocusedImpl\(true\)/.test(code(show)));

const nirn = read('BrowserApiNirnLab.cpp');
const ctor = body(nirn, 'BrowserApiNirnLab::BrowserApiNirnLab()');
check('NirnLab start shows the page', !!ctor && /wantedIsVisible\s*=\s*true/.test(code(ctor)));
check('NirnLab start does not focus it', !!ctor && !/wantedIsFocused\s*=\s*true/.test(code(ctor)));

const watch = body(tilted, 'void BrowserApiTilted::WatchMenus()');
check('WatchMenus adds a sink of its own to the UI', !!watch && /AddEventSink\(&g_menuSink\)/.test(code(watch)));

// The focus is taken before there is a focus menu, so WatchMenus opens the
// menu for it once it is registered and the game keeps its cursor up for it.
const w6200 = watch ? code(watch) : '';
const reg = w6200.indexOf('g_focusMenuRegistered = true');
const open = w6200.search(/if \(focus\)\s*\{\s*QueueFocusMenu\(true\);/);
check('WatchMenus opens the focus menu for the focus taken at start', open >= 0);
check('  after it is registered', reg >= 0 && open > reg);
check('  and takes no focus of its own', !/SetFocusedImpl/.test(w6200));

// #10410: whose cursor it is, and who the presses come from.
const src = path.join(dir, '../..');
const main = code(fs.readFileSync(path.join(src, 'platform_se/skyrim_platform/main.cpp'), 'utf8'));
const update = body(main, 'void OnUpdate(bool usableMouse) noexcept override') || '';
check('the game needs its Cursor Menu and a usable mouse read to take the cursor',
      /if \(cursorMenu && usableMouse\)\s*HandOverStartCursor\(\);/.test(update) &&
      (main.match(/HandOverStartCursor\(\)/g) || []).length === 2);
check('  and until then a closed Cursor Menu does not take the page\'s away',
      /if \(CEFUtils::PagePointer::Start\(\)\.Ours\(\)\) \{\s*\} else if \(!cursorMenu\)/.test(update));
const hand = body(main, 'void HandOverStartCursor()') || '';
const at = (t) => hand.indexOf(t);
check('  it is put where the page\'s is, and drawn there, before it is the game\'s',
      at('*pCursorX = at.x;') >= 0 && at('PlaceCursor(') > at('*pCursorX = at.x;') &&
      at('Start().HandOver()') > at('PlaceCursor('));
check('  and the motion the pointer has already made does not move it again',
      at('SkipMouseMotion()') > 0);
check('the window\'s messages reach the input hook and still the game',
      /SetCallback\([\s\S]*?OnWindowMessage\(message, wParam\);\s*return 0;/.test(main));
const hook = code(fs.readFileSync(path.join(src, 'tilted/hooks/DInputHook.cpp'), 'utf8'));
const msg = body(hook, 'void DInputHook::OnWindowMessage(') || '';
check('they count only while the page has its own cursor',
      /!PagePointer::Start\(\)\.Ours\(\)\)\s*return;/.test(msg));
const poll = body(hook, 'FakeIDirectInputDevice8A::GetDeviceState(') || '';
check('window and device share the button state and the handover lock',
      /unique_lock<std::mutex> lock\(g_mouseSource\);\s*if \(!g_mouse\.Window\(\)\)\s*return;/.test(msg) &&
      /if \(mouse\) \{\s*std::lock_guard<std::mutex> lock\(g_mouseSource\);[\s\S]*?g_mouse\.Take\(read, foreground\)/.test(poll) &&
      /lock\(g_mouseSource\);\s*if \(g_mouse\.PendingLoss\(\)\) \{\s*memset\(outData, 0, outDataLen\);\s*return ret;\s*\}\s*ProcessMouseData\(motion\);/.test(poll) &&
      /g_mouse\.Changed\(index, pressed\)/.test(hook));
check('deactivation only posts a loss, even when the device owns the cursor',
      /^\{\s*switch \(message\) \{\s*case WM_ACTIVATEAPP:\s*if \(!wParam\)\s*g_mouse\.Deactivate\(\);\s*return;/.test(msg) &&
      /if \(g_mouse\.ObserveFocus\(true\)\) \{\s*lock\.unlock\(\);\s*g_listener->OnMouseCaptureLost\(\);\s*lock\.lock\(\);/.test(msg) &&
      /if \(!g_mouse\.Window\(\) \|\| g_mouse\.PendingLoss\(\) \|\| !ShouldReadInput\(\)\)\s*return;/.test(msg));
check('the listener pumps the page after ownership changes and before applying motion',
      /const bool foreground = ShouldReadInput\(\);[\s\S]*?g_mouse\.Take\(read, foreground\)[\s\S]*?OnUpdate\(read\.Usable\(foreground\)\);[\s\S]*?g_forgetMouseMotion\.exchange/.test(poll));
check('focus loss cancels a device press even when the mouse read failed',
      /if \(mouse\) \{\s*std::lock_guard<std::mutex> lock\(g_mouseSource\);\s*cancelCapture = g_mouse\.ObserveFocus\(foreground\);\s*if \(g_mouse\.Take\(read, foreground\)\)[\s\S]*?if \(cancelCapture\)\s*g_listener->OnMouseCaptureLost\(\);[\s\S]*?if \(!read\.Usable\(foreground\)\)/.test(poll));
const cancel = body(main, 'void OnMouseCaptureLost()') || '';
const app = code(fs.readFileSync(path.join(src, 'tilted/ui/MyChromiumApp.cpp'), 'utf8'));
const cancelCapture = body(app, 'void MyChromiumApp::CancelMouseCapture()') || '';
check('a cancelled press cannot click the control at the last cursor position',
      /click\.held = false;\s*presses = \{\};/.test(cancel) && /app->CancelMouseCapture\(\)/.test(cancel) &&
      /SendCaptureLostEvent\(\)/.test(cancelCapture) &&
      !/InjectMouseButton|SendMouseClickEvent/.test(cancel + cancelCapture));
const render = body(code(fs.readFileSync(path.join(src, 'tilted/ui/DX11RenderHandler.cpp'), 'utf8')), 'void DX11RenderHandler::Render(') || '';
check('a frame says once whether it drew the cursor, when it has been drawn',
      (render.match(/CursorDrawn\(\) =/g) || []).length === 2 &&
      render.lastIndexOf('CursorDrawn() = cursorDrawn;') > render.indexOf('m_pSpriteBatch->End();'));

// The arrow and the place a press lands: 20 pixels apart on 24 Dec 2026, at
// 3440x1440 (PageCursor.h; PageCursorTest.cpp runs the sizes).
check(
  'the arrow is drawn around its tip, so its size does not move it off the point',
  /Draw\(\s*m_pCursorTexture\.Get\(\), DirectX::SimpleMath::Vector2\(x, y\), nullptr,\s*DirectX::Colors::White, 0\.f,\s*DirectX::SimpleMath::Vector2\(PageCursor::kTipX, PageCursor::kTipY\),\s*PageCursor::Scale\(/
    .test(render));
check(
  '  where the game has its cursor in that frame, once the cursor is the game\'s',
  /if \(PagePointer::Start\(\)\.Ours\(\)\) \{[\s\S]*?\} else if \(const auto game = GameCursor\(\)\.load\(\);[\s\S]*?x = \*game->x;\s*y = \*game->y;/
    .test(render));
const move =
  body(main,
       'void OnMouseMove(float deltaX, float deltaY) noexcept override') ||
  '';
check(
  'the page is told of a move when the cursor has moved, not as the device is read',
  /if \(!CEFUtils::PagePointer::Start\(\)\.Ours\(\)\) \{[^}]*return;\s*\}/
      .test(move) &&
    /at\.x != moveSent\.x \|\| at\.y != moveSent\.y[\s\S]*?SendMouseMove\(\*app, at\);/
      .test(update));

const sink = body(tilted, 'class MenuSink');
// It may log where the cursor is when the Cursor Menu opens or closes
// (#6200), and nothing more: no show, hide or focus from its events.
const cursorBranch = sink && (code(sink).match(/CursorMenu::MENU_NAME\)\s*\{([^}]*)\}/) || [])[1];
check('its sink answers nothing of the Cursor Menu, which is the game\'s (#6215)',
      !!sink && (!/CursorMenu/.test(code(sink)) ||
        (!!cursorBranch && /^\s*LogCursor\([^;]*\);\s*$/.test(cursorBranch))) &&
      !/AddMessage|QueueFocusMenu|SetFocused|ChromeFocus/.test(code(sink)));
check('its sink hands the Loading Menu to the loading screen',
      !!sink && /LoadingMenu::MENU_NAME\)\s*\{[^}]*TellCover\(LoadingScreen::Cover::Menu::Loading, event->opening\)/.test(code(sink)));

const handler = code(read('EventHandler.cpp'));
const loaded = handler.slice(handler.indexOf('case SKSE::MessagingInterface::kDataLoaded'));
const w = loaded.indexOf('BrowserApiTilted::WatchMenus()');
const t = loaded.indexOf('TickHandler::GetSingleton()->Update()');
check('kDataLoaded starts WatchMenus before the first tick runs a plugin', w >= 0 && t >= 0 && w < t);
const menuEvent = body(handler, 'EventHandler::ProcessEvent(\n  const RE::MenuOpenCloseEvent*');
check("the plugins' lazy menu sink no longer calls the browser itself (no double calls)",
      !!menuEvent && !/OnCursorMenu|OnLoadingScreen|QueueFocusMenu/.test(menuEvent));

if (failed) { console.log(failed + ' check(s) failed'); process.exitCode = 1; }
