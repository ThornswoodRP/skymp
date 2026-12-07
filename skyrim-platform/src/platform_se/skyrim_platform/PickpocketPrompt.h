#pragma once

// THORNSWOOD (Thornswood #8331). Only a person's character offers Skyrim's
// Pickpocket line: platform_lib/PickpocketPromptPatch.h says why and what
// the bytes are.
namespace PickpocketPrompt {
// Called synchronously in SKSEPlugin_Load, before the HUD asks any actor
// for its line.
bool Install();

// A base TESModPlatform's CreateNpc made for a person's appearance. Kept
// until the game destroys the form.
void AddPersonBase(RE::TESNPC* npc);
}
