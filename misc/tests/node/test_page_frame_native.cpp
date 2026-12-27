// Thornswood #7582. PageFrame.h, which keeps the page's newest picture from
// CEF's paint until the game's next frame takes it (DX11RenderHandler). Each
// paint used to queue a whole picture on a deferred context until the next
// frame, so while the game drew no frames a playing video grew the process
// by 8 MB a paint until the PC ran out of memory.
#undef NDEBUG
#include "PageFrame.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

static std::vector<uint8_t> Picture(uint32_t w, uint32_t h, uint8_t fill)
{
  return std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, fill);
}

// The texture the parts go into, as UpdateSubresource puts them there.
struct Texture
{
  uint32_t w, h;
  std::vector<uint8_t> px;
  size_t handed = 0; // bytes, since the last Take
  Texture(uint32_t w_, uint32_t h_)
    : w(w_)
    , h(h_)
    , px(static_cast<size_t>(w_) * h_ * 4, 0)
  {
  }
  bool Take(PageFrame& f, bool whole = false)
  {
    handed = 0;
    return f.Take(
      w, h, whole,
      [&](const uint8_t* from, size_t pitch, const PageFrame::Rect& at) {
        assert(at.x >= 0 && at.y >= 0 && at.width > 0 && at.height > 0);
        assert(at.x + at.width <= static_cast<int>(w) &&
               at.y + at.height <= static_cast<int>(h));
        for (int y = 0; y < at.height; ++y)
          std::memcpy(&px[(static_cast<size_t>(at.y + y) * w + at.x) * 4],
                      from + y * pitch, static_cast<size_t>(at.width) * 4);
        handed += static_cast<size_t>(at.width) * at.height * 4;
        return true;
      });
  }
  int At(int x, int y) const
  {
    return px[(static_cast<size_t>(y) * w + x) * 4];
  }
};

static void Fill(std::vector<uint8_t>& p, uint32_t w, const PageFrame::Rect& r,
                 uint8_t v)
{
  for (int y = r.y; y < r.y + r.height; ++y)
    std::memset(&p[(static_cast<size_t>(y) * w + r.x) * 4], v,
                static_cast<size_t>(r.width) * 4);
}

int main()
{
  const uint32_t w = 1920, h = 1080;
  const size_t one = static_cast<size_t>(w) * h * 4;
  const std::vector<PageFrame::Rect> all{ { 0, 0, static_cast<int>(w),
                                            static_cast<int>(h) } };

  // Nothing painted: nothing to take.
  {
    PageFrame f;
    Texture t(w, h);
    assert(!t.Take(f, true) && t.handed == 0);
  }

  // A thousand paints with no frame between them (the game drawing nothing
  // for half a minute of a 30 fps video) hold two page pictures, not a
  // thousand; the frame then takes the newest, once.
  {
    PageFrame f;
    Texture t(w, h);
    for (int i = 0; i < 1000; ++i) {
      auto p = Picture(w, h, static_cast<uint8_t>(i));
      f.Page(p.data(), w, h, all);
    }
    assert(f.BytesHeld() <= 2 * one + 4096);
    assert(t.Take(f));
    assert(t.At(0, 0) == static_cast<uint8_t>(999) &&
           t.At(1919, 1079) == static_cast<uint8_t>(999));
    assert(!t.Take(f));
    std::cout << "held after 1000 paints: " << f.BytesHeld() << " bytes, one picture is " << one << "\n";
  }

  // A frame that could not take it (no texture) leaves it to be taken next
  // frame; a picture of another size is not taken.
  {
    PageFrame f;
    Texture t(w, h), other(1280, 720);
    auto p = Picture(w, h, 7);
    f.Page(p.data(), w, h, all);
    assert(
      !f.Take(w, h, true, [&](const uint8_t*, size_t, const PageFrame::Rect&) {
        return false;
      }));
    assert(!other.Take(f, true));
    assert(t.Take(f) && t.At(1919, 1079) == 7);
  }

  // A button that lights hands the frame the button and not the page, and a
  // new texture is handed the whole page.
  {
    PageFrame f;
    Texture t(w, h);
    auto p = Picture(w, h, 10);
    f.Page(p.data(), w, h, all);
    assert(t.Take(f) && t.handed == one);
    const PageFrame::Rect button{ 900, 500, 200, 40 };
    Fill(p, w, button, 90);
    f.Page(p.data(), w, h, { button });
    assert(t.Take(f) && t.handed == 200u * 40 * 4);
    assert(t.px == p);
    Texture fresh(w, h);
    assert(fresh.Take(f, true) && fresh.px == p);
  }

  // However the paints and the frames fall between each other, the texture is
  // the page. The changes are small, large, off the edge, over each other and
  // more than are kept apart, and the size of the page changes on the way.
  {
    uint32_t seed = 12345;
    auto next = [&](uint32_t n) {
      seed = seed * 1103515245u + 12345u;
      return (seed >> 8) % n;
    };
    PageFrame f;
    uint32_t pw = 64, ph = 48;
    auto page = Picture(pw, ph, 1);
    Texture t(pw, ph);
    f.Page(page.data(), pw, ph, { { 0, 0, 64, 48 } });
    bool newTexture = false;
    for (int step = 0; step < 20000; ++step) {
      if (next(500) == 0) {
        pw = 40 + next(60);
        ph = 30 + next(40);
        page = Picture(pw, ph, static_cast<uint8_t>(next(256)));
        t = Texture(pw, ph);
        newTexture = true;
        f.Page(page.data(), pw, ph, {}); // a new size is new as a whole
      }
      std::vector<PageFrame::Rect> changed;
      for (uint32_t i = 0, n = next(24); i < n; ++i) {
        const int x = static_cast<int>(next(pw)),
                  y = static_cast<int>(next(ph));
        PageFrame::Rect r{ x, y, 1 + static_cast<int>(next(pw - x)),
                           1 + static_cast<int>(next(ph - y)) };
        Fill(page, pw, r, static_cast<uint8_t>(next(256)));
        if (next(4) == 0) {
          r.x -= 5;
          r.width += 5 + static_cast<int>(pw);
        }
        changed.push_back(r);
      }
      if (!changed.empty())
        f.Page(page.data(), pw, ph, changed);
      if (next(3) == 0) {
        t.Take(f, newTexture);
        newTexture = false;
        assert(t.px == page);
      }
    }
  }

  // The popup (#6882) is drawn over the page, cut to the page, only while
  // open and only at the size it was given; with no page yet it asks for one.
  {
    const uint32_t pw = 8, ph = 6;
    const std::vector<PageFrame::Rect> whole{ { 0, 0, 8, 6 } };
    PageFrame f;
    Texture t(pw, ph);
    auto pop = Picture(4, 3, 200);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::Ignored);
    f.PopupShow(true);
    f.PopupSize({ 6, 4, 4, 3 });
    assert(f.Popup(pop.data(), 3, 3) == PageFrame::PopupPaint::Ignored);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::NeedPage);
    auto page = Picture(pw, ph, 10);
    f.Page(page.data(), pw, ph, whole);
    assert(t.Take(f, true));
    auto over = [&]() { return t.At(6, 4) == 200 && t.At(7, 5) == 200; };
    assert(t.At(0, 0) == 10 && t.At(5, 5) == 10 && over());
    // The page changes under it, and beside it: the popup stays on top.
    Fill(page, pw, { 5, 3, 3, 3 }, 30);
    f.Page(page.data(), pw, ph, { { 5, 3, 3, 3 } });
    assert(t.Take(f) && t.At(5, 3) == 30 && over());
    Fill(page, pw, { 0, 0, 2, 2 }, 40);
    f.Page(page.data(), pw, ph, { { 0, 0, 2, 2 } });
    assert(t.Take(f) && t.handed == 16 && t.At(0, 0) == 40 && over());
    // It changes by itself: only it is handed over.
    pop = Picture(4, 3, 210);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::Composed);
    assert(t.Take(f) && t.handed == 16 && t.At(6, 4) == 210);
    // Closed, the page under it is back, with no paint of the page.
    f.PopupShow(false);
    assert(t.Take(f) && t.px == page);
  }

  std::cout << "PageFrame ok\n";
  return 0;
}
