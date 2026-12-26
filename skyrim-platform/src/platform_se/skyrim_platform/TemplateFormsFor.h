#pragma once
// THORNSWOOD (Thornswood #9799). What TESActorBaseData::CopyFromTemplateForms
// is handed when TESModPlatform.evaluateLeveledNpc builds an NPC from the
// server's template chain.
//
// The game reads the argument as an array of actor bases and copies the
// NPC's templated parts (one template use flag each, kTraits at bit 0 to
// kKeywords at bit 12) from its entries. evaluateLeveledNpc builds the chain
// deepest first, so the NPC's own template already carries everything from
// further down: every entry is that one template, which is right whichever
// entry the game reads a part from.
//
// Until 22 Dec 2026 the call was handed the address of a BSTArray, cast to
// TESActorBase**. The game then read the array's header as actor bases: its
// data pointer as the first, its capacity and size as the next ones, none of
// them an actor base. That is the crash that had formView.ts leave
// evaluateLeveledNpc off ("getLeveledBase crashes too often"), so this game
// drew a leveled NPC's base from the list again instead of the server's.
//
// Header only, without CommonLib, so misc/tests/node builds it on any runner.
#include <array>
#include <cstddef>

namespace TemplateFormsFor {

// Template use flags the game knows, kTraits (1 << 0) to kKeywords (1 << 12).
constexpr std::size_t kFlagCount = 13;

// The array to hand CopyFromTemplateForms for an NPC whose template is
// `tmpl`: that template in every entry.
template <class ActorBase>
std::array<ActorBase*, kFlagCount> Make(ActorBase* tmpl)
{
  std::array<ActorBase*, kFlagCount> forms;
  forms.fill(tmpl);
  return forms;
}

}
