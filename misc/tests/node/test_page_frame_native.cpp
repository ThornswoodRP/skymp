// Thornswood #7582. PageFrame.h, which keeps the page's newest picture from
// CEF's paint until the game's next frame takes it (DX11RenderHandler). Each
// paint used to queue a whole picture on a deferred context until the next
// frame, so while the game drew no frames a playing video grew the process
// by 8 MB a paint until the PC ran out of memory.
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>
#include "PageFrame.h"

static std::vector<uint8_t> Picture(uint32_t w, uint32_t h, uint8_t fill)
{
  return std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, fill);
}

int main()
{
  const uint32_t w = 1920, h = 1080;
  const size_t one = static_cast<size_t>(w) * h * 4;

  // Nothing painted: nothing to take.
  {
    PageFrame f;
    bool called = false;
    assert(!f.Take(w, h, [&](const uint8_t*) { called = true; return true; }));
    assert(!called);
  }

  // A thousand paints with no frame between them (the game drawing nothing
  // for half a minute of a 30 fps video) hold one page and one composed
  // picture, not a thousand; the frame then takes the newest, once.
  {
    PageFrame f;
    for (int i = 0; i < 1000; ++i) {
      auto p = Picture(w, h, static_cast<uint8_t>(i));
      f.Page(p.data(), w, h);
    }
    assert(f.BytesHeld() <= 2 * one + 4096);
    uint8_t seen = 0;
    assert(f.Take(w, h, [&](const uint8_t* v) { seen = v[0]; return true; }));
    assert(seen == static_cast<uint8_t>(999));
    assert(!f.Take(w, h, [&](const uint8_t*) { return true; }));
    std::cout << "held after 1000 paints: " << f.BytesHeld() << " bytes, one picture is " << one << "\n";
  }

  // A frame that could not take it (a failed map) leaves it to be taken next
  // frame; a picture of another size is not taken.
  {
    PageFrame f;
    auto p = Picture(w, h, 7);
    f.Page(p.data(), w, h);
    assert(!f.Take(w, h, [&](const uint8_t*) { return false; }));
    assert(!f.Take(1280, 720, [&](const uint8_t*) { return true; }));
    assert(f.Take(w, h, [&](const uint8_t* v) { return v[0] == 7; }));
  }

  // The popup (#6882) is drawn over the page, cut to the page, only while
  // open and only at the size it was given; with no page yet it asks for one.
  {
    const uint32_t pw = 8, ph = 6;
    PageFrame f;
    auto pop = Picture(4, 3, 200);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::Ignored);
    f.PopupShow(true);
    PageFrame::Rect r;
    r.x = 6; r.y = 4; r.width = 4; r.height = 3;
    f.PopupSize(r);
    assert(f.Popup(pop.data(), 3, 3) == PageFrame::PopupPaint::Ignored);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::NeedPage);
    auto page = Picture(pw, ph, 10);
    f.Page(page.data(), pw, ph);
    std::vector<uint8_t> got;
    assert(f.Take(pw, ph, [&](const uint8_t* v) { got.assign(v, v + pw * ph * 4); return true; }));
    auto px = [&](int x, int y) { return got[(static_cast<size_t>(y) * pw + x) * 4]; };
    assert(px(0, 0) == 10 && px(5, 5) == 10 && px(6, 4) == 200 && px(7, 5) == 200);
    assert(f.Popup(pop.data(), 4, 3) == PageFrame::PopupPaint::Composed);
    f.PopupShow(false);
    f.Page(page.data(), pw, ph);
    assert(f.Take(pw, ph, [&](const uint8_t* v) { got.assign(v, v + pw * ph * 4); return true; }));
    assert(px(6, 4) == 10 && px(7, 5) == 10);
  }

  std::cout << "PageFrame ok\n";
  return 0;
}
