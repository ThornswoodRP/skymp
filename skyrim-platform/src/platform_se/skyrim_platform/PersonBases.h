#pragma once

// THORNSWOOD (Thornswood #8331, #8574). The bases TESModPlatform's CreateNpc
// makes for people's appearances, so the engine can tell a person's
// character (this game's copy of another person, or a look made for one)
// from an NPC. Kept by address until the game destroys the form, so a later
// form at the same address is never taken for one.
//
// A copy's base has its form id set to the local character's own (0x7) once
// its tints are drawn (appearance.ts, applyTints), so a lookup by id finds
// the local character's base, never this one: only the address tells.
namespace PersonBases {
// Called synchronously in SKSEPlugin_Load, before any form is made or
// destroyed: watches TESNPC's destructor.
bool Install();

void Add(RE::TESNPC* npc);

bool Contains(const RE::TESForm* base);

// The actor's own base (data.objectReference, not what a script's
// GetBaseObject resolves) is one CreateNpc made for a person.
bool IsPersonsCharacter(RE::Actor* actor);
}
