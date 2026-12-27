#include "PapyrusSound.h"

#include "MpObjectReference.h"
#include "SpSnippetFunctionGen.h"
#include "WorldState.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <limits>

// THORNSWOOD (Thornswood #8190). Every listener's game assigns its own
// number. A script sees one handle shared by just those listeners.
VarValue PapyrusSound::Play(VarValue self,
                            const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    return VarValue(-1);
  }
  auto source = GetFormPtr<MpObjectReference>(arguments[0]);
  if (!source || !source->GetParent()) {
    return VarValue(-1);
  }
  const auto sound = GetRecordPtr(self);
  if (!sound.rec) {
    return VarValue(-1);
  }
  const auto soundId = sound.ToGlobalId(sound.rec->GetId());
  const auto handle = nextInstance;
  std::vector<Listener> listeners;
  for (auto actor : source->GetActorListeners()) {
    if (!actor->IsCreatedAsPlayer() ||
        actor->GetUserId() == Networking::InvalidUserId) {
      continue;
    }
    auto form = source->GetParent()->LookupFormByIdNoLoad(actor->GetFormId());
    if (form.get() != actor) {
      continue;
    }
    auto args = SpSnippetFunctionGen::SerializeArguments(
      { arguments[0], VarValue(handle) }, source->GetParent(), actor);
    SpSnippet(GetName(), "play", args, soundId)
      .Execute(actor, SpSnippetMode::kNoReturnResult);
    listeners.push_back({ form, actor->GetRuntimeIdentity() });
  }
  if (listeners.empty()) {
    return VarValue(-1);
  }
  if (handle == (std::numeric_limits<int32_t>::max)()) {
    playing.clear();
    nextInstance = 1;
  } else {
    ++nextInstance;
  }
  if (playing.size() >= 4096) {
    playing.erase(playing.begin());
  }
  playing.emplace(handle, std::move(listeners));
  return VarValue(handle);
}

VarValue PapyrusSound::StopInstance(
  VarValue, const std::vector<VarValue>& arguments)
{
  if (arguments.empty() || arguments[0].GetType() != VarValue::kType_Integer) {
    return VarValue::None();
  }
  auto instance = playing.extract(static_cast<int>(arguments[0]));
  if (instance.empty()) {
    return VarValue::None();
  }
  for (const auto& listener : instance.mapped()) {
    auto form = listener.form.lock();
    auto actor = form ? form->AsActor() : nullptr;
    if (actor && actor->HasRuntimeIdentity(listener.runtime) &&
        actor->GetUserId() != Networking::InvalidUserId) {
      auto args = SpSnippetFunctionGen::SerializeArguments(
        { arguments[0] }, actor->GetParent());
      SpSnippet(GetName(), "stopInstance", args)
        .Execute(actor, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

void PapyrusSound::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "Play", &PapyrusSound::Play);
  AddStatic(vm, "StopInstance", &PapyrusSound::StopInstance);
}
