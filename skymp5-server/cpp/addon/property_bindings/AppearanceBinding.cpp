#include "AppearanceBinding.h"
#include "NapiHelper.h"
#include "UpdateAppearanceMessage.h"

Napi::Value AppearanceBinding::Get(Napi::Env env, ScampServer& scampServer,
                                   uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& actor = partOne->worldState.GetFormAt<MpActor>(formId);
  auto& appearanceDump = actor.GetAppearanceAsJson();
  if (!appearanceDump.empty()) {
    return NapiHelper::ParseJson(env, appearanceDump);
  } else {
    return env.Null();
  }
}

void AppearanceBinding::Set(Napi::Env env, ScampServer& scampServer,
                            uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();
  auto& actor = partOne->worldState.GetFormAt<MpActor>(formId);
  if (newValue.IsObject()) {
    auto appearanceDump = NapiHelper::Stringify(env, newValue);
    nlohmann::json j = nlohmann::json::parse(appearanceDump);
    auto appearance = Appearance::FromJson(j);
    auto& world = partOne->worldState;
    if (world.HasEspm() && !world.IsLoadedRace(appearance.raceId)) {
      throw Napi::Error::New(env, "Appearance race is not in the loaded plugins");
    }
    actor.SetAppearance(&appearance);
  } else {
    actor.SetAppearance(nullptr);
  }

  constexpr int kChannelAppearance = 2;

  auto appearance = actor.GetAppearance();

  for (auto listener : actor.GetActorListeners()) {
    // THORNSWOOD (Thornswood #7476): each listener's own copy, with the name
    // its game may be told. See KnownNames.h.
    UpdateAppearanceMessage message;
    message.data =
      appearance ? std::optional<Appearance>(*appearance) : std::nullopt;
    message.idx = actor.GetIdx();
    if (message.data) {
      partOne->knownNames.Apply(actor, *listener, *message.data);
    }
    // TODO: change to SendToUser, probably was deferred only for ability to
    // send text packets
    listener->SendToUserDeferred(message, true, kChannelAppearance, false);
  }
}
