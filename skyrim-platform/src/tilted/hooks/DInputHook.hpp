#pragma once

#include <Stl.hpp>
#include <functional>
#include <memory>
#include <mutex>

class IInputListener;

namespace CEFUtils {
struct DInputHook
{
  static bool& ChromeFocus()
  {
    static bool chromeFocus;
    return chromeFocus;
  }

  struct
  {
    std::mutex m;
    std::vector<std::function<void()>> tasks;
  } share;

  void Task(std::function<void()> f)
  {
    std::lock_guard<std::mutex> l(share.m);
    share.tasks.push_back(f);
  }

  void RunTasks()
  {
    std::vector<std::function<void()>> tasks_;
    {
      std::lock_guard<std::mutex> l(share.m);
      tasks_ = share.tasks;
    }
    for (auto& t : tasks_)
      t();
  }

  TP_NOCOPYMOVE(DInputHook);

  void SetEnabled(bool aEnabled) noexcept
  {
    m_enabled = aEnabled;
    Update();
  }
  [[nodiscard]] bool IsEnabled() const noexcept { return m_enabled; }
  void SetToggleKeys(std::initializer_list<unsigned long> aKeys) noexcept;
  [[nodiscard]] bool IsToggleKey(unsigned int aKey) const noexcept;

  void Acquire() const noexcept;
  void Unacquire() const noexcept;

  static void Install(std::shared_ptr<IInputListener> listener) noexcept;
  // Thornswood: the next mouse read moves nothing, and the motion it held is
  // written to thornswood-input.log. Called once the game's data has loaded
  // (BrowserApiTilted::WatchMenus); DInputHook.cpp says why.
  static void ForgetMouseMotion() noexcept;
  // Thornswood #10410: the next mouse read moves nothing, and nothing else.
  // The game's cursor was just put where the Windows pointer is, and that
  // already holds the motion waiting in the device.
  static void SkipMouseMotion() noexcept;
  // Thornswood #10410: the messages of the game's window (WindowsHook). The
  // game reads the mouse only near the end of its loading, so until its
  // first usable foreground read the presses, the wheel and the moves over
  // the page shown at start come from here.
  static void OnWindowMessage(unsigned int message, uintptr_t wParam) noexcept;
  static DInputHook& Get() noexcept;
  // Thornswood: the HWND of the game's own window, the one it gave
  // DirectInput, or null before it has.
  static void* GameWindow() noexcept;

  void Update() const noexcept;

private:
  DInputHook() noexcept;
  ~DInputHook() = default;

  Set<unsigned long> m_toggleKeys;

  bool m_enabled{ false };
};
}
