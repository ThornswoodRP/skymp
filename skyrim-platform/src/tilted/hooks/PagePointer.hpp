#pragma once

#include <Windows.h>

#include <StartCursor.h>

namespace CEFUtils {
/*
  Thornswood #10410. The Windows pointer as the cursor of the page shown at
  start, until the game's Cursor Menu is up (StartCursor.h says why). The
  render handler says which window the page is drawn in and how large the page
  is; it draws the cursor where Now() says, and MyInputListener sends the
  page's presses there.
*/
struct PagePointer
{
  static StartCursor& Start() noexcept;

  // From the thread that presents.
  static void SetPage(HWND window, uint32_t width, uint32_t height) noexcept;

  static StartCursor::Place Now() noexcept;
};
}
