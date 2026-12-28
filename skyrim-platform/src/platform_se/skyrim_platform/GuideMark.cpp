#include "GuideMark.h"
#include "GuideMarkPatch.h"

// Thornswood #10549. Why, and what the bytes are:
// platform_lib/GuideMarkPatch.h.
namespace {
namespace P = GuideMarkPatch;

using StartFn = void(RE::GuideEffect*);
StartFn* g_start = nullptr;

void Start(RE::GuideEffect* effect)
{
  if (effect->GetTargetActor() != RE::PlayerCharacter::GetSingleton()) {
    // As the game ends one with nowhere to point.
    effect->Dispel(false);
    return;
  }
  g_start(effect);
}
}

bool GuideMark::Install()
{
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("guide mark: unsupported runtime; Clairvoyance is the game's own");
    return false;
  }
  const auto start = REL::ID(P::kStartId).address();
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(start), start,
                  REL::ID(P::kPickQuestId).address())) {
    logger::error("guide mark: the effect's start at {:X} is not the one read; nothing written",
                  start - REL::Module::get().base());
    return false;
  }
  REL::safe_write(start + P::kSite, P::kNothing.data(), P::kNothing.size());
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_GuideEffect[0] };
  g_start = reinterpret_cast<StartFn*>(vtbl.write_vfunc(P::kStartSlot, Start));
  logger::info("guide mark: Clairvoyance points at the person's own map mark");
  return true;
}
