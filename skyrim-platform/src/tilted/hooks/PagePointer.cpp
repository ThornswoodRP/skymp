#include <PagePointer.hpp>

#include <atomic>

namespace {
std::atomic<HWND> g_window{ nullptr };
// Width in the high half and height in the low, so both are read at once.
std::atomic<uint64_t> g_page{ 0 };

bool InFront(HWND window)
{
  const HWND front = GetForegroundWindow();
  if (!front)
    return false;
  if (front == window)
    return true;
  // The game has more than one top level window (DInputHook.cpp).
  DWORD process = 0;
  GetWindowThreadProcessId(front, &process);
  return process == GetCurrentProcessId();
}
}

namespace CEFUtils {
StartCursor& PagePointer::Start() noexcept
{
  static StartCursor s_start;
  return s_start;
}

void PagePointer::SetPage(HWND window, uint32_t width,
                          uint32_t height) noexcept
{
  // A point from the previous viewport is in different page coordinates.
  Start().Presented({});
  g_window = window;
  g_page = (static_cast<uint64_t>(width) << 32) | height;
}

StartCursor::Place PagePointer::Now() noexcept
{
  const HWND window = g_window;
  const uint64_t page = g_page;
  POINT pointer{};
  RECT client{};
  if (!window || !GetCursorPos(&pointer) ||
      !ScreenToClient(window, &pointer) || !GetClientRect(window, &client))
    return {};
  return StartCursor::OnPage(
    pointer.x, pointer.y, InFront(window), client.right - client.left,
    client.bottom - client.top, static_cast<int>(page >> 32),
    static_cast<int>(page & 0xFFFFFFFFu));
}
}
