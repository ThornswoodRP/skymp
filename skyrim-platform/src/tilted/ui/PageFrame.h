#pragma once

// Thornswood #7582. The page's latest picture, kept on the CPU until the
// game's next frame takes it.
//
// WHY. CEF paints the page on its own UI thread whenever the page changes,
// and a page with a video in it (the character page's painting) changes at
// the video's frame rate. Each paint used to be mapped straight into the
// page's texture on a deferred context, and that context's work is only
// handed to the GPU when the game draws its next frame (DX11RenderHandler
// Render, FinishCommandList). A map with WRITE_DISCARD on a deferred context
// keeps every frame's bytes in the command list until then, so while the
// game draws no frames, CEF kept adding a whole picture (8 MB at 1920x1080)
// per paint. On 29 Nov a tester's game sat at the character page while they
// typed in Discord; the game stopped drawing frames, the painting kept
// playing, and within two minutes the process held 22 GB, the PC's 31 GB
// were gone, and libcef stopped the game on its CEF UI thread, in a paint.
//
// So a paint only replaces the one picture kept here, and the frame that
// draws takes the newest one, once. However many paints come between two
// frames, or however long the game stops drawing, this holds one page
// picture, one composed picture and an open popup's picture, and no more.
//
// The popup (#6882): a select's list, which CEF paints apart from the page.
// While one is open, every picture handed on is the page with the popup over
// it, cut to the page.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

class PageFrame
{
public:
  struct Rect
  {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  enum class PopupPaint
  {
    Ignored,  // no popup open, or not the size OnPopupSize gave
    Composed, // drawn over the page's last picture
    NeedPage  // kept, and drawn once the page's picture comes
  };

  // CEF's UI thread: the page's picture, width by height, four bytes a pixel.
  void Page(const uint8_t* view, uint32_t width, uint32_t height)
  {
    std::lock_guard<std::mutex> _(m_lock);
    m_width = width;
    m_height = height;
    m_page.assign(view, view + Bytes(width, height));
    Compose();
  }

  // CEF's UI thread: an open popup's picture.
  PopupPaint Popup(const uint8_t* bytes, int width, int height)
  {
    std::lock_guard<std::mutex> _(m_lock);
    if (!m_popupShown || width != m_popupRect.width ||
        height != m_popupRect.height || width <= 0 || height <= 0)
      return PopupPaint::Ignored;
    m_popup.assign(bytes, bytes + Bytes(width, height));
    if (m_page.size() != Bytes(m_width, m_height) || m_page.empty())
      return PopupPaint::NeedPage;
    Compose();
    return PopupPaint::Composed;
  }

  void PopupShow(bool show)
  {
    std::lock_guard<std::mutex> _(m_lock);
    m_popupShown = show;
    m_popup.clear();
    if (!show)
      m_popupRect = Rect();
  }

  void PopupSize(const Rect& rect)
  {
    std::lock_guard<std::mutex> _(m_lock);
    m_popupRect = rect;
    m_popup.clear();
  }

  // The thread that draws the game's frame: when a picture of this size came
  // since the last one taken, hands it to write (four bytes a pixel, rows of
  // width * 4 bytes, no padding) and returns true. A write that returns false
  // did not take it, so the same picture is offered again next frame.
  template <class Write>
  bool Take(uint32_t width, uint32_t height, Write&& write)
  {
    std::lock_guard<std::mutex> _(m_lock);
    if (!m_fresh || width != m_width || height != m_height ||
        m_frame.size() != Bytes(width, height) || m_frame.empty())
      return false;
    if (!write(static_cast<const uint8_t*>(m_frame.data())))
      return false;
    m_fresh = false;
    return true;
  }

  // What this holds, in bytes, for the test.
  size_t BytesHeld()
  {
    std::lock_guard<std::mutex> _(m_lock);
    return m_page.capacity() + m_frame.capacity() + m_popup.capacity();
  }

private:
  static size_t Bytes(uint32_t width, uint32_t height)
  {
    return static_cast<size_t>(width) * height * 4;
  }

  // The page's last picture with an open popup over it. Called with m_lock.
  void Compose()
  {
    const size_t n = Bytes(m_width, m_height);
    if (m_page.size() != n)
      return;
    m_frame.assign(m_page.begin(), m_page.end());

    const Rect& r = m_popupRect;
    if (m_popupShown && r.width > 0 && r.height > 0 &&
        m_popup.size() == Bytes(r.width, r.height)) {
      const int x0 = (std::max)(r.x, 0);
      const int y0 = (std::max)(r.y, 0);
      const int x1 = (std::min)(r.x + r.width, static_cast<int>(m_width));
      const int y1 = (std::min)(r.y + r.height, static_cast<int>(m_height));
      const size_t row = static_cast<size_t>(m_width) * 4;
      for (int y = y0; y < y1 && x0 < x1; ++y) {
        std::memcpy(m_frame.data() + y * row + static_cast<size_t>(x0) * 4,
                    m_popup.data() +
                      (static_cast<size_t>(y - r.y) * r.width + (x0 - r.x)) *
                        4,
                    static_cast<size_t>(x1 - x0) * 4);
      }
    }
    m_fresh = true;
  }

  std::mutex m_lock;
  uint32_t m_width = 0;
  uint32_t m_height = 0;
  std::vector<uint8_t> m_page;
  std::vector<uint8_t> m_frame;
  std::vector<uint8_t> m_popup;
  bool m_popupShown = false;
  Rect m_popupRect;
  bool m_fresh = false;
};
