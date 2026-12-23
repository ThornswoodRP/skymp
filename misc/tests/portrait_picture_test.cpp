// The picture the Esc menu keeps of the character (Thornswood #9329): which
// pixels of the frame it is, and that one ask makes one picture.
#include "PortraitPicture.h"
#include <cstdio>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

bool Is(PortraitPicture::Box box, uint32_t left, uint32_t top, uint32_t right, uint32_t bottom)
{
  return box.left == left && box.top == top && box.right == right && box.bottom == bottom;
}

int main()
{
  const PortraitPicture::Wanted page{ 0.0586f, 0.2686f, 0.2031f, 0.4535f, L"a.jpg" };
  CHECK(Is(page.Pixels(1280, 860), 75, 231, 335, 621));
  // To the edges and past them it stays inside the frame.
  CHECK(Is(PortraitPicture::Wanted{ 0.f, 0.f, 1.f, 1.f, L"" }.Pixels(1920, 1080), 0, 0, 1920, 1080));
  CHECK(Is(PortraitPicture::Wanted{ -0.5f, 0.9f, 2.f, 0.5f, L"" }.Pixels(100, 100), 0, 90, 100, 100));
  // Never no pixels, whatever the rounding.
  CHECK(Is(PortraitPicture::Wanted{ 1.f, 0.5f, 0.0001f, 0.0001f, L"" }.Pixels(100, 100), 99, 50, 100, 51));

  PortraitPicture picture;
  CHECK(!picture.Take());
  picture.Ask({ 0, 0, 1, 1, L"first" });
  picture.Ask({ 0, 0, 1, 1, L"second" });
  const auto taken = picture.Take();
  CHECK(taken && taken->path == L"second");
  CHECK(!picture.Take());

  if (failed == 0)
    std::printf("the character's picture: all passed\n");
  return failed ? 1 : 0;
}
