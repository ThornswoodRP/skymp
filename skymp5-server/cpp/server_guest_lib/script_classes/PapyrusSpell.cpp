#include "PapyrusSpell.h"

#include "MpActor.h"
#include "ScriptedCast.h"
#include "WorldState.h"
#include "libespm/espm.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <algorithm>
#include <spdlog/spdlog.h>

VarValue PapyrusSpell::Cast(VarValue self,
                            const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("Spell.Cast requires at least 1 argument");
  }
  const auto& spell = GetRecordPtr(self);
  if (!spell.rec) {
    throw std::runtime_error("Spell.Cast - self not found");
  }
  const auto spellId = spell.ToGlobalId(spell.rec->GetId());
  const auto source = GetFormPtr<MpObjectReference>(arguments[0]);
  const auto target = arguments.size() > 1
    ? GetFormPtr<MpObjectReference>(arguments[1])
    : nullptr;
  if (!source || !source->AsActor()) {
    spdlog::warn("Spell.Cast - spell {:x} cast by something that is no actor "
                 "({:x}): the server does only what an actor's does",
                 spellId, source ? source->GetFormId() : 0);
    return VarValue::None();
  }
  ScriptedCast::Cast(*source->AsActor(), target ? *target : *source, spellId);
  return VarValue::None();
}

VarValue PapyrusSpell::IsHostile(VarValue self,
                                 const std::vector<VarValue>& arguments)
{
  const auto spell = GetRecordPtr(self);
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const auto record = espm::Convert<espm::SPEL>(spell.rec);
  if (!record || !worldState) {
    return VarValue(false);
  }
  const auto data = record->GetData(worldState->GetEspmCache());
  return VarValue(
    std::any_of(data.effects.begin(), data.effects.end(), [&](const auto& it) {
      return espm::GetData<espm::MGEF>(spell.ToGlobalId(it.effectFormId),
                                       worldState)
        .data.IsFlagSet(espm::MGEF::Flags::Hostile);
    }));
}

void PapyrusSpell::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "Cast", &PapyrusSpell::Cast);
  AddMethod(vm, "IsHostile", &PapyrusSpell::IsHostile);
}
