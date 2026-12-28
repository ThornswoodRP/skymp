#include "ParalysisLeftToServer.h"

void ParalysisLeftToServer::Install()
{
  using Archetype = RE::EffectSetting::Archetype;
  auto* dataHandler = RE::TESDataHandler::GetSingleton();
  if (!dataHandler) {
    logger::error("ParalysisLeftToServer: no data handler, so this game "
                  "freezes people by itself");
    return;
  }
  // The game picks the class that runs an effect by its archetype as the
  // effect starts. A Script effect with no script runs nothing.
  size_t count = 0;
  for (auto* effect : dataHandler->GetFormArray<RE::EffectSetting>()) {
    if (effect && effect->GetArchetype() == Archetype::kParalysis) {
      effect->data.archetype = Archetype::kScript;
      ++count;
    }
  }
  logger::info("ParalysisLeftToServer: {} effects left to the server", count);
}
