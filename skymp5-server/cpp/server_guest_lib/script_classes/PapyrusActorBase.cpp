#include "PapyrusActorBase.h"

#include "WorldState.h"
#include "libespm/espm.h"
#include "script_objects/EspmGameObject.h"

VarValue PapyrusActorBase::GetRace(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  const auto& base = GetRecordPtr(self);
  const auto npc = espm::Convert<espm::NPC_>(base.rec);
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (!npc || !worldState) {
    return VarValue::None();
  }
  const auto race = worldState->GetEspm().GetBrowser().LookupById(
    base.ToGlobalId(npc->GetData(worldState->GetEspmCache()).race));
  return race.rec ? VarValue(std::make_shared<EspmGameObject>(race))
                  : VarValue::None();
}

void PapyrusActorBase::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetRace", &PapyrusActorBase::GetRace);
}
