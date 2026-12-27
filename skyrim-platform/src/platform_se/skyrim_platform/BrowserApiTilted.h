#pragma once
#include "Settings.h"

#include "NapiHelper.h"

namespace BrowserApiTilted {
Napi::Value SetVisible(const Napi::CallbackInfo& info);
Napi::Value IsVisibleJS(const Napi::CallbackInfo& info);
bool IsVisible();
bool HasInputFocus();
Napi::Value SetFocused(const Napi::CallbackInfo& info);
// Thornswood #3129: shown the way setVisible(true) does it, before any plugin
// can call it, and focused, with the Windows pointer as its cursor until the
// game has one (StartCursor.h, Thornswood #10410).
void ShowAtStart();
// From kDataLoaded: the Loading Menu reaches the page whether or not a
// plugin listens for menus, the page's focus menu (PageFocusMenu.h) is
// registered with the game's UI and opened for a focus already taken.
void WatchMenus();
Napi::Value IsFocused(const Napi::CallbackInfo& info);
Napi::Value LoadUrl(const Napi::CallbackInfo& info);
Napi::Value ExecuteJavaScript(const Napi::CallbackInfo& info);
// Thornswood #3130: the page's loading screen goes up or down (WatchMenus).
void OnLoadingScreen(bool up);
}
