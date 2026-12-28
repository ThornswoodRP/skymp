#include "QuietCastingHook.h"
#include "QuietCasters.h"

/*
  THORNSWOOD PATCH (Thornswood #9823). ActorMagicCaster's virtual 0x1B is
  PrepareSound (Address Library id 34169 in 1.6.1170). The game calls it when
  a spell is put in the hand, once for each of its sounds, and again just
  before it plays one that isn't ready. When there is still none after that,
  it plays nothing.
*/
namespace {
using PrepareSoundFn = void(RE::ActorMagicCaster*, RE::MagicSystem::SoundID,
                            RE::MagicItem*);
PrepareSoundFn* _PrepareSound = nullptr;

void PrepareSound(RE::ActorMagicCaster* self, RE::MagicSystem::SoundID sound,
                  RE::MagicItem* spell)
{
  const auto caster = self->GetCasterAsActor();
  if (caster && QuietCasters::GetSingleton().Has(caster->GetFormID())) {
    return;
  }
  _PrepareSound(self, sound, spell);
}
}

void QuietCastingHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ActorMagicCaster[0] };
  _PrepareSound =
    reinterpret_cast<PrepareSoundFn*>(vtbl.write_vfunc(0x1B, PrepareSound));
  logger::info("ActorMagicCaster hooked so a quiet caster's spells make no "
               "sound");
}
