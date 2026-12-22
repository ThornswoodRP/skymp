#include "CompassDotsApi.h"
#include "CompassDots.h"

#include <cmath>
#include <stdexcept>

Napi::Value CompassDotsApi::SetCompassDots(const Napi::CallbackInfo& info)
{
  auto list = NapiHelper::ExtractArray(info[0], "dots");
  std::vector<CompassDots::Dot> dots;
  dots.reserve(list.Length());
  for (uint32_t i = 0; i < list.Length(); ++i) {
    auto row = NapiHelper::ExtractObject(list.Get(i), "dot");
    CompassDots::Dot dot;
    dot.x = NapiHelper::ExtractDouble(row.Get("x"), "x");
    dot.y = NapiHelper::ExtractDouble(row.Get("y"), "y");
    dot.color = NapiHelper::ExtractUInt32(row.Get("color"), "color");
    if (!std::isfinite(dot.x) || !std::isfinite(dot.y) ||
        dot.color > 0xffffff) {
      throw std::runtime_error("a dot needs a finite x and y and a color "
                               "from 0 to 0xffffff");
    }
    dots.push_back(dot);
  }
  CompassDots::List::GetSingleton().Set(std::move(dots));
  return info.Env().Undefined();
}
