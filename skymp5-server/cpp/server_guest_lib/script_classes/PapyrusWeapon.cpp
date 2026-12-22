#include "PapyrusWeapon.h"

#include "MpActor.h"
#include "MpObjectReference.h"
#include "SpSnippet.h"
#include "libespm/WEAP.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"

// Fire(akSource, akAmmo = None): the weapon goes off at the source, as a dart
// trap's does at one of its ports (Thornswood #8493). A shot is the game's
// own physics, which the server has none of, so the game of everybody near
// the source fires it. Each game hurts its own character with what hits it
// and reports the health that is left, as it does for a fall.
VarValue PapyrusWeapon::Fire(VarValue self,
                             const std::vector<VarValue>& arguments)
{
  const auto& weapon = GetRecordPtr(self);
  if (!weapon.rec || weapon.rec->GetType() != espm::WEAP::kType) {
    throw std::runtime_error("Weapon.Fire - self is not a weapon");
  }
  if (arguments.empty()) {
    throw std::runtime_error("Weapon.Fire requires at least 1 argument");
  }
  const auto source = GetFormPtr<MpObjectReference>(arguments[0]);
  if (!source) {
    return VarValue::None();
  }

  const auto worldState = source->GetParent();
  // None for the ammunition is a form the game does not find: the weapon's
  // own projectile.
  uint32_t ammoId = 0;
  if (arguments.size() > 1 && arguments[1] != VarValue::None()) {
    const auto& ammo = GetRecordPtr(arguments[1]);
    ammoId = ammo.rec ? ammo.ToGlobalId(ammo.rec->GetId()) : 0;
  }
  SpSnippetObjectArgument sourceArg, ammoArg;
  sourceArg.formId =
    SpSnippet::MakeLongFormId(worldState, source->GetFormId());
  sourceArg.type = "ObjectReference";
  ammoArg.formId = ammoId;
  ammoArg.type = "Ammo";

  const uint32_t weaponId = weapon.ToGlobalId(weapon.rec->GetId());
  for (auto listener : source->GetActorListeners()) {
    SpSnippet(GetName(), "Fire", { sourceArg, ammoArg }, weaponId)
      .Execute(listener, SpSnippetMode::kNoReturnResult);
  }
  return VarValue::None();
}

void PapyrusWeapon::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "Fire", &PapyrusWeapon::Fire);
}
