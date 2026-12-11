#pragma once

// THORNSWOOD (Thornswood #8331, #8599). Skyrim's own Pickpocket line: once
// only on a person's character (#8331), and since #8599 on nobody, because
// robbery is Rob on Thornswood's panel. platform_lib/PickpocketPromptPatch.h
// says what the bytes are; PickpocketPrompt.cpp's OffersPickpocketLine is
// the answer the patch asks.
namespace PickpocketPrompt {
// Called synchronously in SKSEPlugin_Load, before the HUD asks any actor
// for its line.
bool Install();

// A base TESModPlatform's CreateNpc made for a person's appearance. Kept
// until the game destroys the form.
void AddPersonBase(RE::TESNPC* npc);
}
