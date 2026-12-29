#include "InvisibilityLeftToServer.h"

void InvisibilityLeftToServer::Install()
{
  using Archetype = RE::EffectSetting::Archetype;
  auto* dataHandler = RE::TESDataHandler::GetSingleton();
  if (!dataHandler) {
    logger::error("InvisibilityLeftToServer: no data handler, so this game "
                  "hides whoever casts Invisibility by itself");
    return;
  }
  // The game picks the class that runs an effect by its archetype as the
  // effect starts. A Script effect with no script runs nothing. The shader
  // and the art on whoever it lands on would stay for the spell's whole
  // time, so those go too; the art in the caster's hand stays.
  size_t count = 0;
  for (auto* effect : dataHandler->GetFormArray<RE::EffectSetting>()) {
    if (effect && effect->GetArchetype() == Archetype::kInvisibility &&
        effect->data.castingType !=
          RE::MagicSystem::CastingType::kConstantEffect) {
      effect->data.archetype = Archetype::kScript;
      effect->data.effectShader = nullptr;
      effect->data.hitEffectArt = nullptr;
      ++count;
    }
  }
  logger::info("InvisibilityLeftToServer: {} effects left to the server",
               count);
}
