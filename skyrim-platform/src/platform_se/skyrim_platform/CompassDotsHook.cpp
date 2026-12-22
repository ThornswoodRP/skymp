#include "CompassDotsHook.h"
#include "CompassDots.h"

#include <RE/H/HUDObject.h>
#include <RE/N/NiCamera.h>
#include <RE/P/PlayerCamera.h>
#include <RE/P/PlayerCharacter.h>

#include <array>
#include <string>

/*
  THORNSWOOD PATCH (Thornswood #9816). Compass is the part of the HUD that
  tells the HUD movie, once a frame, which way you look and where its markers
  go. Its Update is wrapped in its vtable: the game does all of its own first,
  then each dot of CompassDots is put on the same strip.

  A dot is an empty clip in the strip's own MarkerHolder with a circle drawn
  in it, so the movie's mask cuts it at the ends of the bar, and it hides and
  scales with the compass. The clips live in the movie and are looked up by
  name each frame, so a HUD the game built again gets its dots again.

  The game's marker list is not used: it holds the frames of one symbol, and
  none of them is a plain dot of a colour we choose.

  This runs where the game itself writes to the movie, and only there.
*/
namespace {
using UpdateFn = void(RE::HUDObject*);
UpdateFn* _Update = nullptr;

constexpr const char* kCompass =
  "_root.HUDMovieBaseInstance.CompassShoutMeterHolder.Compass";
constexpr const char* kZeroX = "_root.HUDMovieBaseInstance.CompassZeroX";
constexpr const char* kThreeSixtyX =
  "_root.HUDMovieBaseInstance.CompassThreeSixtyX";

// In the movie's units, 720 to the height of the screen. The bar is 26.6
// high and the markers stand on its middle line, so the dot is in the lower
// part of the bar, under the letters.
constexpr double kDotRadius = 3.3;
constexpr double kDotY = 9.0;

// How many clips this movie may still show from the frame before.
size_t g_drawn = 0;

std::optional<double> Number(const RE::GFxValue& from, const char* name)
{
  RE::GFxValue value;
  if (!from.GetMember(name, &value) || !value.IsNumber()) {
    return std::nullopt;
  }
  return value.GetNumber();
}

std::optional<double> Number(const RE::GFxMovieView& movie, const char* path)
{
  RE::GFxValue value;
  if (!movie.GetVariable(&value, path) || !value.IsNumber()) {
    return std::nullopt;
  }
  return value.GetNumber();
}

std::optional<double> CameraHeading()
{
  auto* camera = RE::PlayerCamera::GetSingleton();
  if (!camera || !camera->cameraRoot) {
    return std::nullopt;
  }
  auto& children = camera->cameraRoot->children;
  for (uint16_t i = 0; i < children.size(); ++i) {
    auto* child = children[i].get();
    auto* view = child ? netimmerse_cast<RE::NiCamera*>(child) : nullptr;
    if (view) {
      // The first row of the world to camera matrix is the way to the right
      // edge of the screen.
      return CompassDots::ViewHeading(view->worldToCam[0][0],
                                      view->worldToCam[0][1]);
    }
  }
  return std::nullopt;
}

void DrawCircle(RE::GFxValue& clip, uint32_t color)
{
  clip.Invoke("clear");
  clip.Invoke("beginFill",
              std::array<RE::GFxValue, 2>{ static_cast<double>(color),
                                           100.0 });
  clip.Invoke("moveTo", std::array<RE::GFxValue, 2>{ kDotRadius, 0.0 });
  // Eight curves make the circle. A curve's control point is where the lines
  // that touch the circle at its two ends meet.
  constexpr int kCurves = 8;
  constexpr double kHalf = 3.14159265358979323846 / kCurves;
  for (int i = 1; i <= kCurves; ++i) {
    const double end = 2 * i * kHalf;
    const double middle = end - kHalf;
    const double out = kDotRadius / std::cos(kHalf);
    clip.Invoke("curveTo",
                std::array<RE::GFxValue, 4>{
                  std::cos(middle) * out, std::sin(middle) * out,
                  std::cos(end) * kDotRadius, std::sin(end) * kDotRadius });
  }
  clip.Invoke("endFill");
  clip.SetMember("thornswoodColor", static_cast<double>(color));
}

void PlaceDot(RE::GFxValue& holder, size_t index, uint32_t color, double x)
{
  const auto name = "ThornswoodDot" + std::to_string(index);
  RE::GFxValue clip;
  if (!holder.GetMember(name.c_str(), &clip) || !clip.IsDisplayObject()) {
    RE::GFxValue depth;
    if (!holder.Invoke("getNextHighestDepth", &depth) || !depth.IsNumber() ||
        !holder.CreateEmptyMovieClip(
          &clip, name.c_str(), static_cast<int32_t>(depth.GetNumber()))) {
      return;
    }
  }
  if (Number(clip, "thornswoodColor") != static_cast<double>(color)) {
    DrawCircle(clip, color);
  }
  RE::GFxValue::DisplayInfo info;
  info.SetPosition(x, kDotY);
  info.SetVisible(true);
  clip.SetDisplayInfo(info);
}

void HideDot(const RE::GFxValue& holder, size_t index)
{
  const auto name = "ThornswoodDot" + std::to_string(index);
  RE::GFxValue clip;
  if (holder.GetMember(name.c_str(), &clip) && clip.IsDisplayObject()) {
    RE::GFxValue::DisplayInfo info;
    info.SetVisible(false);
    clip.SetDisplayInfo(info);
  }
}

void DrawDots(RE::HUDObject* self)
{
  const auto dots = CompassDots::List::GetSingleton().Get();
  if (dots.empty() && g_drawn == 0) {
    return;
  }
  auto* movie = self->view.get();
  RE::GFxValue compass, rect, holder, mask;
  if (!movie || !movie->GetVariable(&compass, kCompass) ||
      !compass.IsDisplayObject() ||
      !compass.GetMember("DirectionRect", &rect) || !rect.IsDisplayObject() ||
      !rect.GetMember("MarkerHolder", &holder) || !holder.IsDisplayObject() ||
      !compass.GetMember("CompassMask_mc", &mask) || !mask.IsDisplayObject()) {
    return;
  }

  const auto zeroX = Number(*movie, kZeroX);
  const auto threeSixtyX = Number(*movie, kThreeSixtyX);
  const auto rectX = Number(rect, "_x");
  const auto maskWidth = Number(mask, "_width");
  const auto heading = CameraHeading();
  auto* person = RE::PlayerCharacter::GetSingleton();
  const bool known =
    zeroX && threeSixtyX && rectX && maskWidth && heading && person;

  for (size_t i = 0; i < dots.size(); ++i) {
    std::optional<double> x;
    if (known) {
      const auto here = person->GetPosition();
      const double to =
        CompassDots::Heading(dots[i].x - here.x, dots[i].y - here.y);
      x = CompassDots::OnStrip(CompassDots::Turn(to - *heading), *maskWidth,
                               *zeroX, *threeSixtyX, *rectX);
    }
    if (x) {
      PlaceDot(holder, i, dots[i].color, *x);
    } else {
      HideDot(holder, i);
    }
  }
  for (size_t i = dots.size(); i < g_drawn; ++i) {
    HideDot(holder, i);
  }
  g_drawn = dots.size();
}

void Update(RE::HUDObject* self)
{
  _Update(self);
  if (self) {
    DrawDots(self);
  }
}
}

void CompassDotsHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_Compass[0] };
  _Update = reinterpret_cast<UpdateFn*>(vtbl.write_vfunc(0x1, Update));
  logger::info("Compass hooked for the dots plugins put on it");
}
