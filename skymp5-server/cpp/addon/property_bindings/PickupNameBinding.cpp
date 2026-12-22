#include "PickupNameBinding.h"

/*
  THORNSWOOD PATCH (Thornswood #9215). The name an item that is its own
  reference was dropped with (MpObjectReference::GetPickupExtra, #8404), or
  "" for none. The gamemode keeps what wears or spoils on an item in its
  name ("Wolf Carcass (3 days left)", "Wolf Carcass (spoiled)"), and the
  engine carries that name onto the ground and back into a pack, but until
  now the gamemode could not read it while the item lay there. A Hunter
  works a carcass dropped on the ground (Patrick's answer A on
  q-9215-hb-carrywork, 21 Dec 2026), and whether its meat is spoiled is in
  that name. Read only: the name is the entry's, set when it was dropped.
*/
Napi::Value PickupNameBinding::Get(Napi::Env env, ScampServer& scampServer,
                                   uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  const auto& extra = refr.GetPickupExtra();
  if (!extra || extra->reference != formId || !extra->name) {
    return Napi::String::New(env, "");
  }
  return Napi::String::New(env, *extra->name);
}
