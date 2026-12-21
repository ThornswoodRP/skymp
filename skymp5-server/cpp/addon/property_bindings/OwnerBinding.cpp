#include "OwnerBinding.h"
#include "NapiHelper.h"

/*
  THORNSWOOD (Thornswood #9080). Who owns a reference, as the gamemode says.

  What is taken out of a container, or picked up off the ground, is stolen
  from the reference's owner (MpObjectReference::OwnerOfThis). The load order
  says who that is for its own references and cells (XOWN), but not who has
  claimed a house, who keeps a stall or a drop box, or who set something
  down. So the gamemode says it here:

    mp.set(id, 'owner', characterId)   a person's: taking from it is theft
                                       from them, unless they take it
    mp.set(id, 'owner', 0)             nobody's: taking from it is no theft
    mp.set(id, 'owner', null)          as the load order has it again

  An NPC_ or a FACT of the load order may be named the same way. mp.get
  answers what was set, or null when nothing was. Saved with the reference.
*/
Napi::Value OwnerBinding::Get(Napi::Env env, ScampServer& scampServer,
                              uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();
  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  const auto owner = refr.GetOwnerSet();
  if (!owner) {
    return env.Null();
  }
  return Napi::Number::New(env, *owner);
}

void OwnerBinding::Set(Napi::Env env, ScampServer& scampServer,
                       uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();
  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  if (newValue.IsNull() || newValue.IsUndefined()) {
    refr.SetOwner(std::nullopt);
    return;
  }
  refr.SetOwner(NapiHelper::ExtractUInt32(newValue, "newValue"));
}
