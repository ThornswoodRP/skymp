#include "KnownNames.h"
#include "Appearance.h"
#include "MpActor.h"
#include "UpdateAppearanceMessage.h"
#include "WorldState.h"
#include <algorithm>

void KnownNames::SetOnlyKnown(bool on) noexcept
{
  onlyKnown = on;
}

bool KnownNames::IsOnlyKnown() const noexcept
{
  return onlyKnown;
}

bool KnownNames::Knows(const MpActor& emitter,
                       const MpObjectReference& listener) const
{
  if (!onlyKnown) {
    return true;
  }
  if (emitter.GetFormId() == listener.GetFormId()) {
    return true;
  }
  // Thornswood #9920. A copy of a person tells no more than the person does:
  // it goes by their name only where they do.
  if (const auto person = emitter.GetCopiedPerson()) {
    if (person == listener.GetFormId()) {
      return true;
    }
    const auto it = known.find(listener.GetFormId());
    return it != known.end() && it->second.count(person) > 0;
  }
  // Only a character somebody plays has a name to learn. An actor with no
  // profile (an NPC, a creature) keeps the name its record gives it.
  if (emitter.GetProfileId() < 0) {
    return true;
  }
  auto it = known.find(listener.GetFormId());
  return it != known.end() && it->second.count(emitter.GetFormId()) > 0;
}

void KnownNames::Apply(const MpActor& emitter,
                       const MpObjectReference& listener,
                       Appearance& appearance) const
{
  if (!Knows(emitter, listener)) {
    appearance.name = kStranger;
  }
}

void KnownNames::SetKnown(WorldState& worldState, uint32_t listenerFormId,
                          const std::vector<uint32_t>& knownFormIds)
{
  std::unordered_set<uint32_t> next(knownFormIds.begin(), knownFormIds.end());
  next.erase(listenerFormId);

  auto& was = known[listenerFormId];
  std::vector<uint32_t> changed;
  for (auto id : was) {
    if (!next.count(id)) {
      changed.push_back(id);
    }
  }
  for (auto id : next) {
    if (!was.count(id)) {
      changed.push_back(id);
    }
  }
  was = std::move(next);

  if (!onlyKnown || changed.empty()) {
    return;
  }

  // The listener's game is told again only about people it has streamed in:
  // anybody else is sent their name, as it may be seen, when they stream in.
  auto listenerForm = worldState.LookupFormByIdNoLoad(listenerFormId);
  MpActor* listener = listenerForm ? listenerForm->AsActor() : nullptr;
  if (!listener) {
    return;
  }
  for (auto id : changed) {
    auto emitterForm = worldState.LookupFormByIdNoLoad(id);
    MpActor* emitter = emitterForm ? emitterForm->AsActor() : nullptr;
    if (!emitter) {
      continue;
    }
    auto& listeners = emitter->GetActorListeners();
    if (std::find(listeners.begin(), listeners.end(), listener) ==
        listeners.end()) {
      continue;
    }
    auto appearance = emitter->GetAppearance();
    if (!appearance) {
      continue;
    }
    UpdateAppearanceMessage message;
    message.idx = emitter->GetIdx();
    message.data = *appearance;
    Apply(*emitter, *listener, *message.data);
    listener->SendToUser(message, true);
  }
}
