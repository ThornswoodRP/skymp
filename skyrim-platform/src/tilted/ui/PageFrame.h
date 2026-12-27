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
// So a paint only replaces what is kept here, and the frame that draws takes
// what changed since the last one, once. However many paints come between two
// frames, or however long the game stops drawing, this holds two page pictures
// and an open popup's picture, and no more.
//
// ONLY WHAT CHANGED. CEF says which part of the page each paint changed, and
// a button lit or a letter typed is a small part. Every paint used to be
// copied whole twice here and a third time into the texture, 20 MB each time
// at 3440x1440, with the frame that draws waiting for CEF's two, so the game
// lost time to the page on every frame that followed a paint. Now only the
// changed part goes the whole way, and the drawing thread never waits for a
// copy: CEF's thread writes its own picture, and the two are swapped.
//
// The popup (#6882): a select's list, which CEF paints apart from the page.
// While one is open it goes over the page in the texture whenever it or the
// page under it changed, cut to the page. The page's part under it goes back
// when it closes or moves.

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

  // CEF's UI thread, the only one that calls this: the page's picture, width
  // by height, four bytes a pixel, and the parts of it that are new. A picture
  // of another size is new as a whole.
  void Page(const uint8_t* view, uint32_t width, uint32_t height,
            const std::vector<Rect>& changed)
  {
    const size_t n = Bytes(width, height);
    const Rect whole = Whole(width, height);
    std::vector<Rect> fresh;
    if (width != m_backWidth || height != m_backHeight) {
      fresh.push_back(whole);
      m_behind.clear();
      m_backWidth = width;
      m_backHeight = height;
    } else {
      for (const Rect& r : changed)
        Add(fresh, Cut(r, whole));
    }
    // The picture written here is the one before the last, so it also takes
    // what the last paint changed.
    std::vector<Rect> stale = fresh;
    for (const Rect& r : m_behind)
      Add(stale, r);
    m_back.resize(n);
    for (const Rect& r : stale)
      Copy(m_back.data(), view, width, r);
    m_behind = fresh;

    std::lock_guard<std::mutex> _(m_lock);
    if (width != m_width || height != m_height) {
      m_width = width;
      m_height = height;
      m_pending.clear();
      // The other picture is of the old size: all of it is behind.
      m_behind.assign(1, whole);
    }
    m_page.swap(m_back);
    for (const Rect& r : fresh)
      Add(m_pending, r);
  }

  // CEF's UI thread: an open popup's picture.
  PopupPaint Popup(const uint8_t* bytes, int width, int height)
  {
    std::lock_guard<std::mutex> _(m_lock);
    if (!m_popupShown || width != m_popupRect.width ||
        height != m_popupRect.height || width <= 0 || height <= 0)
      return PopupPaint::Ignored;
    m_popup.assign(bytes, bytes + Bytes(width, height));
    m_popupFresh = true;
    return m_page.empty() ? PopupPaint::NeedPage : PopupPaint::Composed;
  }

  void PopupShow(bool show)
  {
    std::lock_guard<std::mutex> _(m_lock);
    UncoverPopup();
    m_popupShown = show;
    if (!show)
      m_popupRect = Rect();
  }

  void PopupSize(const Rect& rect)
  {
    std::lock_guard<std::mutex> _(m_lock);
    UncoverPopup();
    m_popupRect = rect;
  }

  // The thread that draws the game's frame: hands write each part of the page
  // that is new since the last take, or the whole page when whole is asked
  // for (a new texture), as its first pixel, the bytes from one row to the
  // next, and where in the page it goes. Returns whether anything was handed
  // over. A write that returns false did not take it, so the same parts are
  // offered again next frame.
  template <class Write>
  bool Take(uint32_t width, uint32_t height, bool whole, Write&& write)
  {
    std::lock_guard<std::mutex> _(m_lock);
    if (width != m_width || height != m_height ||
        m_page.size() != Bytes(width, height) || m_page.empty())
      return false;
    const Rect page = Whole(width, height);
    if (whole)
      m_pending.assign(1, page);

    const Rect popup = m_popup.empty() ? Rect() : Cut(m_popupRect, page);
    bool drawPopup = !Empty(popup) && m_popupFresh;
    for (const Rect& r : m_pending)
      drawPopup = drawPopup || !Empty(Cut(r, popup));
    if (m_pending.empty() && !drawPopup)
      return false;

    const size_t row = static_cast<size_t>(width) * 4;
    for (const Rect& r : m_pending) {
      if (!write(static_cast<const uint8_t*>(m_page.data()) + r.y * row +
                   static_cast<size_t>(r.x) * 4,
                 row, r))
        return false;
    }
    if (drawPopup) {
      const size_t popupRow = static_cast<size_t>(m_popupRect.width) * 4;
      if (!write(static_cast<const uint8_t*>(m_popup.data()) +
                   (popup.y - m_popupRect.y) * popupRow +
                   static_cast<size_t>(popup.x - m_popupRect.x) * 4,
                 popupRow, popup))
        return false;
    }
    m_pending.clear();
    m_popupFresh = false;
    return true;
  }

  // What this holds, in bytes, for the test.
  size_t BytesHeld()
  {
    std::lock_guard<std::mutex> _(m_lock);
    return m_page.capacity() + m_back.capacity() + m_popup.capacity();
  }

private:
  static size_t Bytes(uint32_t width, uint32_t height)
  {
    return static_cast<size_t>(width) * height * 4;
  }

  static Rect Whole(uint32_t width, uint32_t height)
  {
    return { 0, 0, static_cast<int>(width), static_cast<int>(height) };
  }

  static bool Empty(const Rect& r) { return r.width <= 0 || r.height <= 0; }

  // The part of a inside b.
  static Rect Cut(const Rect& a, const Rect& b)
  {
    const int x0 = (std::max)(a.x, b.x);
    const int y0 = (std::max)(a.y, b.y);
    const int x1 = (std::min)(a.x + a.width, b.x + b.width);
    const int y1 = (std::min)(a.y + a.height, b.y + b.height);
    if (x0 >= x1 || y0 >= y1)
      return Rect();
    return { x0, y0, x1 - x0, y1 - y0 };
  }

  static bool Holds(const Rect& a, const Rect& b)
  {
    return a.x <= b.x && a.y <= b.y && a.x + a.width >= b.x + b.width &&
      a.y + a.height >= b.y + b.height;
  }

  // One more part to copy. A part inside another is copied once, and many
  // parts become the one around them all, which holds every one of them.
  static void Add(std::vector<Rect>& parts, const Rect& r)
  {
    if (Empty(r))
      return;
    for (const Rect& p : parts) {
      if (Holds(p, r))
        return;
    }
    parts.erase(std::remove_if(parts.begin(), parts.end(),
                               [&](const Rect& p) { return Holds(r, p); }),
                parts.end());
    parts.push_back(r);
    if (parts.size() <= kParts)
      return;
    int x0 = r.x, y0 = r.y, x1 = r.x + r.width, y1 = r.y + r.height;
    for (const Rect& p : parts) {
      x0 = (std::min)(x0, p.x);
      y0 = (std::min)(y0, p.y);
      x1 = (std::max)(x1, p.x + p.width);
      y1 = (std::max)(y1, p.y + p.height);
    }
    parts.assign(1, Rect{ x0, y0, x1 - x0, y1 - y0 });
  }

  static void Copy(uint8_t* to, const uint8_t* from, uint32_t width,
                   const Rect& r)
  {
    const size_t row = static_cast<size_t>(width) * 4;
    const size_t left = static_cast<size_t>(r.x) * 4;
    const size_t bytes = static_cast<size_t>(r.width) * 4;
    if (bytes == row) {
      std::memcpy(to + r.y * row, from + r.y * row, row * r.height);
      return;
    }
    for (int y = r.y; y < r.y + r.height; ++y)
      std::memcpy(to + y * row + left, from + y * row + left, bytes);
  }

  // The page goes back where the popup was. Called with m_lock.
  void UncoverPopup()
  {
    if (!m_popup.empty())
      Add(m_pending, Cut(m_popupRect, Whole(m_width, m_height)));
    m_popup.clear();
    m_popupFresh = false;
  }

  static constexpr size_t kParts = 16;

  // CEF's UI thread only: the picture the next paint writes, its size, and
  // the parts of it the last paint changed and it does not have.
  std::vector<uint8_t> m_back;
  uint32_t m_backWidth = 0;
  uint32_t m_backHeight = 0;
  std::vector<Rect> m_behind;

  // Both threads, with m_lock.
  std::mutex m_lock;
  uint32_t m_width = 0;
  uint32_t m_height = 0;
  std::vector<uint8_t> m_page;
  std::vector<Rect> m_pending;
  std::vector<uint8_t> m_popup;
  bool m_popupShown = false;
  bool m_popupFresh = false;
  Rect m_popupRect;
};
