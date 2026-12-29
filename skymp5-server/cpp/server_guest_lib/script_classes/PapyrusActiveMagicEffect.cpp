#include "PapyrusActiveMagicEffect.h"

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "WorldState.h"
#include "script_objects/EspmGameObject.h"

ActiveMagicEffectGameObject* PapyrusActiveMagicEffect::EffectOf(
  const VarValue& self) const
{
  if (self.GetType() != VarValue::kType_Object) {
    return nullptr;
  }
  return dynamic_cast<ActiveMagicEffectGameObject*>(
    static_cast<IGameObject*>(self));
}

VarValue PapyrusActiveMagicEffect::ActorById(uint32_t formId) const
{
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (!worldState) {
    return VarValue::None();
  }
  auto& form = worldState->LookupFormById(formId);
  if (!form || !form->AsActor()) {
    return VarValue::None();
  }
  return VarValue(form->ToGameObject());
}

VarValue PapyrusActiveMagicEffect::GetTargetActor(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto effect = EffectOf(self);
  return effect ? ActorById(effect->GetTargetId()) : VarValue::None();
}

VarValue PapyrusActiveMagicEffect::GetCasterActor(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto effect = EffectOf(self);
  return effect ? ActorById(effect->GetCasterId()) : VarValue::None();
}

VarValue PapyrusActiveMagicEffect::GetBaseObject(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto effect = EffectOf(self);
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (!effect || !worldState) {
    return VarValue::None();
  }
  auto lookup =
    worldState->GetEspm().GetBrowser().LookupById(effect->GetBaseEffectId());
  if (!lookup.rec) {
    return VarValue::None();
  }
  return VarValue(std::make_shared<EspmGameObject>(lookup));
}

VarValue PapyrusActiveMagicEffect::GetMagnitude(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto effect = EffectOf(self);
  return VarValue(static_cast<double>(effect ? effect->GetMagnitude() : 0.f));
}

VarValue PapyrusActiveMagicEffect::GetDuration(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto effect = EffectOf(self);
  return VarValue(static_cast<double>(effect ? effect->GetDuration() : 0.f));
}

VarValue PapyrusActiveMagicEffect::Dispel(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (auto effect = EffectOf(self); effect && worldState) {
    auto& scripts = worldState->GetMagicEffectScripts();
    scripts.Finish(scripts.Find(effect));
  }
  return VarValue::None();
}

VarValue PapyrusActiveMagicEffect::RegisterForSingleUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(
      "ActiveMagicEffect.RegisterForSingleUpdate requires one argument");
  }
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (auto effect = EffectOf(self); effect && worldState) {
    worldState->GetMagicEffectScripts().RegisterForSingleUpdate(
      effect, static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusActiveMagicEffect::RegisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("ActiveMagicEffect.RegisterForUpdate requires one argument");
  }
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (auto effect = EffectOf(self); effect && worldState) {
    worldState->GetMagicEffectScripts().RegisterForUpdate(
      effect, static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusActiveMagicEffect::UnregisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  if (auto effect = EffectOf(self); effect && worldState) {
    worldState->GetMagicEffectScripts().UnregisterForUpdate(effect);
  }
  return VarValue::None();
}

VarValue PapyrusActiveMagicEffect::RegisterForAnimationEvent(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error("ActiveMagicEffect.RegisterForAnimationEvent "
                             "requires two arguments");
  }
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const auto effect = EffectOf(self);
  const auto sender = GetFormPtr<MpObjectReference>(arguments[0]);
  // The server hears an effect's own target, which is all a spell asks for.
  if (!effect || !worldState || !sender ||
      sender->GetFormId() != effect->GetTargetId()) {
    return VarValue(false);
  }
  worldState->GetMagicEffectScripts().RegisterForAnimationEvent(
    effect, sender->GetFormId(), static_cast<const char*>(arguments[1]));
  return VarValue(true);
}

VarValue PapyrusActiveMagicEffect::UnregisterForAnimationEvent(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error("ActiveMagicEffect.UnregisterForAnimationEvent "
                             "requires two arguments");
  }
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const auto effect = EffectOf(self);
  const auto sender = GetFormPtr<MpObjectReference>(arguments[0]);
  if (effect && worldState && sender) {
    worldState->GetMagicEffectScripts().UnregisterForAnimationEvent(
      effect, sender->GetFormId(), static_cast<const char*>(arguments[1]));
  }
  return VarValue::None();
}

void PapyrusActiveMagicEffect::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetTargetActor", &PapyrusActiveMagicEffect::GetTargetActor);
  AddMethod(vm, "GetCasterActor", &PapyrusActiveMagicEffect::GetCasterActor);
  AddMethod(vm, "GetBaseObject", &PapyrusActiveMagicEffect::GetBaseObject);
  AddMethod(vm, "GetMagnitude", &PapyrusActiveMagicEffect::GetMagnitude);
  AddMethod(vm, "GetDuration", &PapyrusActiveMagicEffect::GetDuration);
  AddMethod(vm, "Dispel", &PapyrusActiveMagicEffect::Dispel);
  AddMethod(vm, "RegisterForSingleUpdate",
            &PapyrusActiveMagicEffect::RegisterForSingleUpdate);
  AddMethod(vm, "RegisterForUpdate", &PapyrusActiveMagicEffect::RegisterForUpdate);
  AddMethod(vm, "RegisterForAnimationEvent",
            &PapyrusActiveMagicEffect::RegisterForAnimationEvent);
  AddMethod(vm, "UnregisterForAnimationEvent",
            &PapyrusActiveMagicEffect::UnregisterForAnimationEvent);
  AddMethod(vm, "UnregisterForUpdate",
            &PapyrusActiveMagicEffect::UnregisterForUpdate);
}
