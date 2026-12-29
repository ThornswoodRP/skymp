#include "PapyrusMessage.h"

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "SpSnippetFunctionGen.h"
#include "WorldState.h"

VarValue PapyrusMessage::Show(VarValue self,
                              const std::vector<VarValue>& arguments)
{
  // Thornswood #10588. What a spell's script says is for whoever cast it:
  // Tevral's Sensor tells its caster of somebody else's health, and told the
  // one it was cast on.
  const auto effect = compatibilityPolicy && self.HasMetaStackId()
    ? compatibilityPolicy->FindRunningEffect(self.GetMetaStackId())
    : nullptr;
  if (effect) {
    const auto form = compatibilityPolicy->GetWorldState()->LookupFormById(
      effect->GetCasterId());
    const auto caster = form ? form->AsActor() : nullptr;
    if (caster && caster->IsCreatedAsPlayer()) {
      const auto args = SpSnippetFunctionGen::SerializeArguments(
        arguments, caster->GetParent(), caster);
      return VarValue(SpSnippet(GetName(), "Show", args,
                                SpSnippetFunctionGen::GetFormId(self))
                        .Execute(caster, SpSnippetMode::kReturnResult));
    }
  }
  return ExecuteSpSnippetAndGetPromise(GetName(), "Show", compatibilityPolicy,
                                       self, arguments, true,
                                       SpSnippetMode::kReturnResult);
}

void PapyrusMessage::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "Show", &PapyrusMessage::Show);
}
