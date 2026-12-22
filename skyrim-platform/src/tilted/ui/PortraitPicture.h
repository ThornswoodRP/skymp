#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

// The picture of the character the Esc menu asks to keep (Thornswood #9329):
// which part of the screen, and the file it goes to. Asked for on the game's
// thread and taken by the thread that draws the frame; the newest ask stands.
// No Windows types here, so misc/tests/portrait_picture_test.cpp runs it.
class PortraitPicture
{
public:
  struct Box
  {
    uint32_t left, top, right, bottom;
  };

  struct Wanted
  {
    float left, top, width, height; // shares of the screen, from its top left
    std::wstring path;

    // Always inside the screen and at least one pixel each way.
    Box Pixels(uint32_t screenWidth, uint32_t screenHeight) const
    {
      const auto cut = [](float from, float size, uint32_t whole) {
        const float all = static_cast<float>(whole);
        const auto low = static_cast<uint32_t>(
          std::clamp(std::round(from * all), 0.f, all - 1.f));
        const auto high = static_cast<uint32_t>(std::clamp(
          std::round((from + size) * all), static_cast<float>(low) + 1.f, all));
        return std::pair{ low, high };
      };
      const auto across = cut(left, width, screenWidth);
      const auto down = cut(top, height, screenHeight);
      return { across.first, down.first, across.second, down.second };
    }
  };

  void Ask(Wanted wanted)
  {
    std::lock_guard lock(m_lock);
    m_wanted = std::move(wanted);
  }

  std::optional<Wanted> Take()
  {
    std::lock_guard lock(m_lock);
    return std::exchange(m_wanted, std::nullopt);
  }

private:
  std::mutex m_lock;
  std::optional<Wanted> m_wanted;
};
