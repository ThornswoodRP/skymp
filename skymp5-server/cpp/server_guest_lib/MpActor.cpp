#include "MpActor.h"
#include "ActorCombatValues.h"
#include <cmath>
#include "SpellcastingRobes.h"
#include "ActiveMagicEffectsMap.h"
#include "PerkEntryPoints.h"
#include "Quests.h"
#include "MagicEffectScripts.h"
#include "ActorValues.h"
#include "ChangeFormGuard.h"
#include "CropRegeneration.h"
#include "EvaluateTemplate.h"
#include "FormCallbacks.h"
#include "GetBaseActorValues.h"
#include "LeveledListUtils.h"
#include "LocationalDataUtils.h"
#include "MathUtils.h"
#include "MpChangeForms.h"
#include "MsgType.h"
#include "ServerState.h"
#include "SpSnippet.h"
#include "SpSnippetFunctionGen.h"
#include "WeaponCharge.h"
#include "WorldState.h"
#include "gamemode_events/DeathEvent.h"
#include "gamemode_events/DropItemEvent.h"
#include "gamemode_events/DyingEvent.h"
#include "gamemode_events/EatItemEvent.h"
#include "gamemode_events/FallDamageEvent.h"
#include "gamemode_events/ReadBookEvent.h"
#include "gamemode_events/RespawnEvent.h"
#include "libespm/IterateFields.h"
#include "libespm/espm.h"
#include "papyrus-vm/Utils.h"
#include "script_objects/EspmGameObject.h"
#include <NiPoint3.h>
#include <TimeUtils.h>
#include <algorithm>
#include <vector>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>

#include "ChangeValuesMessage.h"
#include "HitMods.h"
#include "HostStopMessage.h"
#include "KillMoveMessage.h"
#include "SetInventoryMessage.h"
#include "SpellCastMessage.h"
#include "TeleportMessage.h"
#include "UpdateAnimationMessage.h"
#include "UpdateEquipmentMessage.h"
#include "UpdateMovementMessage.h"
#include "UpdatePropertyMessage.h"

// for PlaceAtMe used in MpActor::DropItem
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/MpFormGameObject.h"

struct MpActor::Impl
{
  // TODO: consider optimizing data structure and/or general refactoring
  std::set<std::shared_ptr<DestroyEventSink>> destroyEventSinks;
  std::set<std::shared_ptr<DisableEventSink>> disableEventSinks;

  std::map<uint32_t, Viet::Promise<VarValue>> snippetPromises;
  uint32_t snippetIndex = 0;
  uint32_t respawnTimerIndex = 0;
  bool isRespawning = false;
  bool isBlockActive = false;
  // See MpActor::IsBlockJustRaised.
  std::optional<std::chrono::system_clock::time_point> blockRaisedAt;
  std::optional<std::chrono::system_clock::time_point> blockLoweredAt;
  bool blockRaisedRested = false;
  std::chrono::steady_clock::time_point lastAttributesUpdateTimePoint;
  struct HitMemory
  {
    uint32_t targetId = 0;
    size_t hand = 1;
    std::chrono::steady_clock::time_point at;
  };
  // Oldest first. One entry per target and hand (Thornswood #8647).
  std::vector<HitMemory> lastHitTimesLRU;
  // Protect only the value just restored. A stale stamina sample may follow
  // a drink in the same packet as a fresh health loss after a fall (#8899).
  std::unordered_map<espm::ActorValue, std::chrono::steady_clock::time_point>
    restorationTimePoints = { { espm::ActorValue::Health, {} },
                              { espm::ActorValue::Stamina, {} },
                              { espm::ActorValue::Magicka, {} } };
  uint32_t blockActiveCount = 0;
  std::vector<std::pair<uint32_t, MpObjectReference*>> droppedItemsQueue;
  // THORNSWOOD (Thornswood #8993). Arrows shot and not yet landed, by ammo.
  std::map<uint32_t, uint32_t> arrowsInFlight;
  struct DrawnShot
  {
    uint32_t ammoId = 0;
    float power = 1.f;
    std::chrono::steady_clock::time_point at;
  };
  std::vector<DrawnShot> drawnShots;
  std::optional<AnimationData> animationData;
  // THORNSWOOD PATCH (Thornswood #3159). See MpActor::BenchStock.
  std::optional<MpActor::BenchStock> benchStock;
  float serverMovementSpeed = 0;
  // Thornswood #7312. See MpActor::UpdateServerMovement.
  bool serverMovementRunning = false;
  // Degrees from the way it faces (Thornswood #10552).
  float serverMovementDirection = 0.f;
  // The race the speeds were read for, and the speeds.
  std::optional<std::pair<uint32_t, MpActor::ServerMovementSpeeds>>
    serverMovementSpeeds;
  uint32_t serverCombatTarget = 0;
  std::chrono::steady_clock::time_point serverCombatUntil{};
  // Thornswood #6720. See MpActor::DrawServerWeapon.
  std::chrono::steady_clock::time_point serverWeaponDrawnAt{};
  std::chrono::steady_clock::time_point serverStaggerUntil{};
  // Thornswood #10534. See MpActor::HoldBySpell, by kind.
  std::array<std::optional<SpellHolds::Hold>, SpellHolds::kKinds> spellHolds;
  uint64_t lastSpellHoldId = 0;
  // Thornswood #8986. See MpActor::BeginServerSwing.
  uint64_t serverSwing = 0;
  std::chrono::system_clock::time_point serverSwingEnd{};
  std::chrono::system_clock::time_point serverSwingFirstHit{};
  // Thornswood #10192. See MpActor::NoteServerShot: weapon, and until when.
  std::vector<std::pair<uint32_t, std::chrono::system_clock::time_point>>
    serverShots;
  // Thornswood #10536. See MpActor::ServerCast.
  std::optional<ServerCast> serverCast;
  // Thornswood #4507. See MpActor::SetPendingKillMove.
  struct PendingKillMove
  {
    uint32_t killerId = 0;
    uint32_t idleId = 0;
  };
  std::optional<PendingKillMove> pendingKillMove;

  struct SelfHealingCast
  {
    uint32_t spell = 0;
    float healthPerSecond = 0.f;
    float magickaPerSecond = 0.f;
    float available = 0.f;
    std::chrono::system_clock::time_point accounted{};
    std::optional<std::chrono::system_clock::time_point> stopped;
  };
  std::array<SelfHealingCast, 2> selfHealing;
  float selfHealingPaid = 0.f;
  float selfHealingMagicka = 0.f;

  struct BoundWeapon
  {
    uint32_t formId = 0;
    std::chrono::system_clock::time_point until{};
    bool worn = false;
  };
  std::array<BoundWeapon, 2> boundWeapons;
  // THORNSWOOD (Thornswood #9672). See GiveSpellPerk: perk, and until when.
  std::vector<std::pair<uint32_t, std::chrono::system_clock::time_point>>
    spellPerks;
  // THORNSWOOD (Thornswood #9889). See RecordSpellInFlight, oldest first.
  struct SpellInFlight
  {
    uint32_t spellId = 0;
    float durationMult = 1.f;
    std::chrono::system_clock::time_point flightEnds{};
    std::vector<uint32_t> landedOn;
  };
  std::vector<SpellInFlight> spellsInFlight;
  // THORNSWOOD (Thornswood #9919). See BeginSpellStream, by hand.
  struct SpellStream
  {
    uint32_t spellId = 0;
    float durationMult = 1.f;
    std::chrono::milliseconds flight{};
    std::optional<std::chrono::system_clock::time_point> landsUntil;
    uint64_t id = 0; // Thornswood #10532
    // Thornswood #10579. The staff it comes from, or 0, whose charge has paid
    // for it until then.
    uint32_t staffId = 0;
    std::chrono::system_clock::time_point paidUntil{};
  };
  std::array<SpellStream, 2> spellStreams;
  uint64_t lastSpellStreamId = 0;
  SpellWards::State spellWards; // Thornswood #10535
  std::array<uint32_t, 2> heldScrolls{}; // See HoldsScroll, by hand.
  // THORNSWOOD (Thornswood #9889). See SetGhost.
  bool ghost = false;

  // THORNSWOOD. See NumberTeleportForOwnClient. 0: nothing outstanding.
  uint32_t newestTeleportSeq = 0;
  // THORNSWOOD (#6247). See TakeClientMove and NumberRelayedMove.
  Networking::UserId lastMoveUser = Networking::InvalidUserId;
  uint32_t lastMoveSeq = 0;
  FallReports falls;
  uint32_t lastRelayedMoveSeq = 0;
  uint64_t runtimeIdentity = 0;
  uint64_t runtimeLifeIdentity = 0;
  bool hostedAuthorityReleased = false;
  uint64_t godModeRuntime = 0;

  // THORNSWOOD PATCH (Thornswood #8391). See MpActor::StartValueOverTime.
  // Keyed by an id no other actor's entry ever has, so a tick queued for an
  // actor that was since replaced at the same form id finds nothing.
  struct ValueOverTime
  {
    espm::ActorValue av = espm::ActorValue::None;
    float perSecond = 0.f;
    bool detrimental = false;
    bool noDeathDispel = false;
    uint32_t secondsLeft = 0;
    std::optional<uint32_t> timerId;
    uint32_t causeId = 0; // Thornswood #9919
    MpActor::ActiveEffect source; // Thornswood #10588
  };
  std::map<uint64_t, ValueOverTime> valuesOverTime;

  // THORNSWOOD PATCH (Thornswood #8408). See MpActor::StartHeldValueChange.
  struct HeldValueChange
  {
    espm::ActorValue av = espm::ActorValue::None;
    float maxDelta = 0.f;
    float currentDelta = 0.f;
    bool noDeathDispel = false;
    std::optional<uint32_t> timerId;
    uint32_t effectId = 0; // Thornswood #8416
    uint32_t spellId = 0;  // Thornswood #10588
  };
  std::map<uint64_t, HeldValueChange> heldValueChanges;

  // Thornswood #10588. Whose the rates in activeMagicEffects are. Nothing
  // for one that was on already as the actor came into the world.
  std::map<espm::ActorValue, MpActor::ActiveEffect> rateSources;

  // THORNSWOOD PATCH (Thornswood #8416). See MpActor::SetGamemodeValueAdds.
  std::map<espm::ActorValue, float> gamemodeValueAdds;

  // THORNSWOOD (Thornswood #9919). See MpActor::ModActorValue.
  std::map<espm::ActorValue, float> scriptValueMods;
  bool soulTaken = false; // See MpActor::TakeSoul.
  // THORNSWOOD PATCH (Thornswood #9823). See MpActor::SetGamemodeHitMods.
  std::map<std::string, float> gamemodeHitMods;
  std::optional<std::chrono::system_clock::time_point> lastBlockedHitAt;
  // Thornswood #9823. See RememberSwing.
  std::optional<float> staminaAtSwing;
};

namespace {
constexpr auto kSelfHealingWindow = std::chrono::seconds(3);


uint64_t NextRuntimeIdentity() noexcept
{
  static std::atomic<uint64_t> next{1};
  auto value = next.load(std::memory_order_relaxed);
  while (value != std::numeric_limits<uint64_t>::max()) {
    if (next.compare_exchange_weak(value, value + 1,
                                  std::memory_order_relaxed)) return value;
  }
  // Zero revokes identity permanently at exhaustion, including in the
  // noexcept disconnect path. Never wrap and reuse an earlier revision.
  return 0;
}

// THORNSWOOD (#1688). The SPIT type of a spell list entry. A leveled spell
// list (LVSP) or a missing record is answered as a castable spell, so it is
// never taken for one of the Player record's abilities.
espm::SPEL::SpellType SpellTypeOf(WorldState* worldState,
                                  uint32_t spellId)
{
  if (!worldState) {
    return espm::SPEL::SpellType::Spell;
  }
  const auto lookupRes =
    worldState->GetEspm().GetBrowser().LookupById(spellId);
  const auto spel = espm::Convert<espm::SPEL>(lookupRes.rec);
  if (!spel) {
    return espm::SPEL::SpellType::Spell;
  }
  const auto data = spel->GetData(worldState->GetEspmCache());
  return data.spellItem ? data.spellItem->type : espm::SPEL::SpellType::Spell;
}

void RestoreActorValuePatched(MpActor* actor, espm::ActorValue actorValue,
                              float value)
{
  actor->RestoreActorValue(actorValue, value);
  actor->UpdateNextRestorationTime(actorValue, std::chrono::seconds{ 5 });
}

}

void MpActor::UpdateNextRestorationTime(espm::ActorValue av,
                                        std::chrono::seconds duration) noexcept
{
  if (av == espm::ActorValue::Health) pImpl->falls.Restored();
  auto it = pImpl->restorationTimePoints.find(av);
  if (it != pImpl->restorationTimePoints.end()) {
    it->second = std::chrono::steady_clock::now() + duration;
  }
}

bool MpActor::ShouldSkipRestoration(espm::ActorValue av) const noexcept
{
  const auto it = pImpl->restorationTimePoints.find(av);
  return it != pImpl->restorationTimePoints.end() &&
    it->second > std::chrono::steady_clock::now();
}

void MpActor::BeginSelfHealing(size_t hand, uint32_t spell, float healthPerSecond,
                              float magickaPerSecond,
                              std::chrono::system_clock::time_point now)
{
  auto& cast = pImpl->selfHealing.at(hand);
  if (cast.spell == spell && !cast.stopped) {
    return; // One running cast per hand, including repeated engine events.
  }
  const auto keepsSession = [now](const auto& handCast) {
    return handCast.spell &&
      (!handCast.stopped || now - *handCast.stopped <= kSelfHealingWindow);
  };
  if (std::none_of(pImpl->selfHealing.begin(), pImpl->selfHealing.end(),
                   keepsSession)) {
    pImpl->selfHealing = {};
    pImpl->selfHealingPaid = 0.f;
    pImpl->selfHealingMagicka =
      GetActorValues().magickaPercentage * GetMaximumValues().magicka;
  }
  cast = { spell, healthPerSecond, magickaPerSecond, 0.f, now, {} };
}

void MpActor::EndSelfHealing(size_t hand, uint32_t spell,
                            std::chrono::system_clock::time_point now)
{
  auto& cast = pImpl->selfHealing.at(hand);
  if (cast.spell && (!spell || cast.spell == spell) && !cast.stopped) {
    cast.stopped = now;
  }
}

float MpActor::ReconcileSelfHealing(float requested, float naturallyAllowed,
                                   std::optional<float> magicka,
                                   std::chrono::system_clock::time_point now)
{
  // The client sends vitals every two seconds while casting Healing. Bound
  // unused healing and the time for a final sample after the cast ends.
  for (auto& cast : pImpl->selfHealing) {
    if (!cast.spell) {
      continue;
    }
    if (cast.stopped && now - *cast.stopped > kSelfHealingWindow) {
      cast = {};
      continue;
    }
    const auto until = cast.stopped.value_or(now);
    const auto elapsed = std::chrono::duration<float>(
      until - std::max(cast.accounted, until - kSelfHealingWindow)).count();
    if (elapsed > 0.f) {
      cast.available = std::min(
        cast.available + elapsed * cast.healthPerSecond,
        kSelfHealingWindow.count() * cast.healthPerSecond);
      cast.accounted = until;
    }
  }

  const auto hasCredit = [](const auto& cast) { return cast.available > 0.f; };
  if (std::none_of(pImpl->selfHealing.begin(), pImpl->selfHealing.end(),
                   hasCredit)) {
    return naturallyAllowed;
  }
  const auto maximum = GetMaximumValues();
  if (magicka && std::isfinite(*magicka)) {
    const float spent = (GetActorValues().magickaPercentage -
                         std::clamp(*magicka, 0.f, 1.f)) * maximum.magicka;
    if (spent > 0.f) {
      pImpl->selfHealingPaid = std::min(pImpl->selfHealingPaid + spent,
                                      pImpl->selfHealingMagicka);
    }
  }
  if (!std::isfinite(requested) || requested <= naturallyAllowed) {
    return naturallyAllowed;
  }

  float accepted = naturallyAllowed;
  for (auto& cast : pImpl->selfHealing) {
    if (!hasCredit(cast)) {
      continue;
    }
    const float magickaPerHealth = cast.magickaPerSecond / cast.healthPerSecond;
    const float affordable = magickaPerHealth > 0.f
      ? pImpl->selfHealingPaid / magickaPerHealth
      : cast.available;
    const float used = std::clamp((requested - accepted) * maximum.health,
                                 0.f, std::min(cast.available, affordable));
    pImpl->selfHealingPaid = std::max(
      0.f, pImpl->selfHealingPaid - used * magickaPerHealth);
    pImpl->selfHealingMagicka = std::max(
      0.f, pImpl->selfHealingMagicka - used * magickaPerHealth);
    cast.available -= used;
    accepted += used / maximum.health;
  }
  return std::clamp(accepted, 0.f, 1.f);
}

MpActor::MpActor(const LocationalData& locationalData_,
                 const FormCallbacks& callbacks_, uint32_t optBaseId)
  : MpObjectReference(locationalData_, callbacks_,
                      optBaseId == 0 ? 0x7 : optBaseId, "NPC_")
{
  pImpl.reset(new Impl);
  asActor = this;
  InvalidateRuntimeIdentity();
}

uint64_t MpActor::GetRuntimeIdentity() const noexcept
{
  return pImpl->runtimeIdentity;
}

uint64_t MpActor::GetRuntimeLifeIdentity() const noexcept
{
  return pImpl->runtimeLifeIdentity;
}

void MpActor::InvalidateRuntimeIdentity(bool preserveLife) noexcept
{
  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSprinting,
                           false);
  pImpl->falls.Discard();
  // A previous owner or life can no longer have a restore in flight.
  for (auto& entry : pImpl->restorationTimePoints) entry.second = {};
  pImpl->selfHealing = {};
  pImpl->boundWeapons = {};
  pImpl->spellPerks.clear();
  pImpl->spellsInFlight.clear();
  pImpl->spellStreams = {};
  pImpl->spellWards = {};
  pImpl->selfHealingPaid = 0.f;
  pImpl->selfHealingMagicka = 0.f;
  pImpl->runtimeIdentity = NextRuntimeIdentity();
  // A killing blow still belongs to this body. Revival, reload and ownership
  // changes revoke it; exhaustion revokes both tokens permanently.
  if (!preserveLife || !pImpl->runtimeIdentity)
    pImpl->runtimeLifeIdentity = pImpl->runtimeIdentity;
  ++pImpl->respawnTimerIndex;
  pImpl->isRespawning = false;
}

bool MpActor::HasRuntimeIdentity(uint64_t expected) const
{
  return expected != 0 && GetRuntimeIdentity() == expected && GetParent() &&
    GetParent()->LookupFormById(GetFormId()).get() == this;
}

void MpActor::ReleaseHostedActors() noexcept
{
  if (auto world = GetParent()) {
    for (auto it = world->hosters.begin(); it != world->hosters.end();) {
      if (it->second != GetFormId()) {
        ++it;
        continue;
      }
      const auto remoteId = it->first;
      it = world->hosters.erase(it);
      const auto& form = world->LookupFormByIdNoLoad(remoteId);
      if (form && form->AsActor()) {
        form->AsActor()->MarkHostAuthorityReleased();
      }
    }
  }
}

void MpActor::HandOffHostedActors()
{
  auto world = GetParent();
  if (!world) {
    ReleaseHostedActors();
    return;
  }
  std::vector<uint32_t> held;
  for (const auto& [remoteId, hosterId] : world->hosters) {
    if (hosterId == GetFormId()) {
      held.push_back(remoteId);
    }
  }
  ReleaseHostedActors();
  for (auto remoteId : held) {
    const auto& form = world->LookupFormByIdNoLoad(remoteId);
    if (auto refr = dynamic_cast<MpObjectReference*>(form.get())) {
      refr->UpdateHoster(0);
    }
  }
}

bool MpActor::CompareAndSetActorProperty(int32_t expectedProfileId,
  const InventoryPropertyChange& property)
{
  constexpr uint64_t maxLife = 9007199254740991;
  if (expectedProfileId <= 0 || GetProfileId() != expectedProfileId ||
      blockSaving ||
      !property.expectedRuntimeIdentity ||
      !HasRuntimeIdentity(*property.expectedRuntimeIdentity)) return false;
  if (property.name.empty() || property.name.size() > 128 ||
      property.name.front() == '_' || property.expectedDump.size() > 16 * 1024 ||
      property.replacementDump.size() > 16 * 1024)
    throw std::runtime_error("Invalid actor metadata property");
  const auto life = nlohmann::json::parse(
    GetDynamicFields().GetValueDump("_skympNpcLifeGeneration"));
  if (!life.is_null() && (!life.is_number_integer() || life < 0 || life > maxLife))
    throw std::runtime_error("Invalid persisted actor lifeGeneration");
  if (property.expectedLifeGeneration > maxLife ||
      property.expectedLifeGeneration != (life.is_null() ? 0 : life.get<uint64_t>())) return false;
  const auto expected = nlohmann::json::parse(property.expectedDump);
  const auto replacement = nlohmann::json::parse(property.replacementDump).dump();
  if (replacement.size() > 16 * 1024)
    throw std::runtime_error("Invalid actor metadata property size");
  if (nlohmann::json::parse(GetDynamicFields().GetValueDump(property.name)) != expected)
    return false;
  DynamicFields nextFields = GetDynamicFields();
  nextFields.SetValueDump(property.name, replacement);
  // No inventory or receipt edit: a later whole-character snapshot preserves
  // the current goods while an earlier inventory save may remain in flight.
  auto snapshot = GetChangeForm();
  snapshot.dynamicFields = nextFields;
  auto world = GetParent();
  if (!world || !world->RequestPreparedSave(*this, std::move(snapshot))) return false;
  CommitPreparedDynamicFields(std::move(nextFields));
  return true;
}

bool MpActor::HasAuthoritativeSpellList() const
{
  return GetDynamicFields().GetValueDump("_skympAuthoritativeSpells") == "true";
}

bool MpActor::CompareAndSetActorPropertyAndSpells(int32_t expectedProfileId,
  const InventoryPropertyChange& property,
  const std::vector<uint32_t>& expectedSpells,
  const std::vector<uint32_t>& replacementSpells, bool visibleByOwner)
{
  constexpr size_t maxBytes = 1024 * 1024;
  constexpr uint64_t maxLife = 9007199254740991;
  if (property.name.empty() || property.name.size() > 128 ||
      property.name.front() == '_' || property.expectedDump.size() > maxBytes ||
      property.replacementDump.size() > maxBytes)
    throw std::runtime_error("Invalid character knowledge property");
  auto world = GetParent();
  if (!world) return false;
  const auto checkedSpells = [&](const std::vector<uint32_t>& ids) {
    if (ids.size() > 4096) throw std::runtime_error("Too many learned spells");
    LearnedSpells result;
    for (auto id : ids) {
      if (!id || id >= 0xff000000 ||
          !espm::Convert<espm::SPEL>(world->GetEspm().GetBrowser().LookupById(id).rec))
        throw std::runtime_error("Learned spells require valid base SPEL records");
      if (result.IsSpellLearned(id)) throw std::runtime_error("Duplicate learned spell");
      result.LearnSpell(id);
    }
    return result;
  };
  const auto expectedLearned = checkedSpells(expectedSpells);
  auto nextLearned = checkedSpells(replacementSpells);
  const auto expected = nlohmann::json::parse(property.expectedDump);
  const auto replacement = nlohmann::json::parse(property.replacementDump).dump();
  if (replacement.size() > maxBytes) throw std::runtime_error("Character knowledge property too large");
  const auto life = nlohmann::json::parse(GetDynamicFields().GetValueDump("_skympNpcLifeGeneration"));
  if (!life.is_null() && (!life.is_number_integer() || life < 0 || life > maxLife))
    throw std::runtime_error("Invalid persisted actor lifeGeneration");
  if (expectedProfileId <= 0 || GetProfileId() != expectedProfileId || blockSaving ||
      !property.expectedRuntimeIdentity || !HasRuntimeIdentity(*property.expectedRuntimeIdentity) ||
      property.expectedLifeGeneration > maxLife ||
      property.expectedLifeGeneration != (life.is_null() ? 0 : life.get<uint64_t>()) ||
      ChangeForm().learnedSpells != expectedLearned ||
      nlohmann::json::parse(GetDynamicFields().GetValueDump(property.name)) != expected)
    return false;
  auto nextFields = GetDynamicFields();
  nextFields.SetValueDump(property.name, replacement);
  nextFields.SetValueDump("_skympAuthoritativeSpells", "true");
  auto message = PreparePropertyMessage_(this, property.name.c_str(), replacement);
  auto snapshot = GetChangeForm();
  snapshot.dynamicFields = nextFields;
  snapshot.learnedSpells = nextLearned;
  if (!world->RequestPreparedSave(*this, std::move(snapshot))) return false;
  CommitPreparedKnowledge(std::move(nextFields), std::move(nextLearned));
  // Publication is best effort after the indivisible live/save commit. A
  // transport error cannot turn a completed transaction into a false refusal.
  try {
    if (visibleByOwner) GetActorToSendTo().SendToUser(message, true);
    for (auto id : expectedSpells) {
      if (!ChangeForm().learnedSpells.IsSpellLearned(id))
        SpSnippet("Actor", "RemoveSpell", {SpSnippetObjectArgument{SpSnippet::MakeLongFormId(world, id), "Spell"}}, GetFormId())
          .Execute(this, SpSnippetMode::kNoReturnResult);
    }
    for (auto id : replacementSpells) {
      if (!expectedLearned.IsSpellLearned(id))
        SpSnippet("Actor", "AddSpell", {SpSnippetObjectArgument{SpSnippet::MakeLongFormId(world, id), "Spell"}, false}, GetFormId())
          .Execute(this, SpSnippetMode::kNoReturnResult);
    }
  } catch (const std::exception& error) {
    spdlog::error("Knowledge commit {:x} publication failed: {}", GetFormId(), error.what());
  }
  return true;
}

bool MpActor::CompareAndSetActorInventoryAndEquipment(
  int32_t expectedProfileId, const InventoryEquipmentChange& change)
{
  constexpr uint64_t kMaxLife = 9007199254740991;
  if (expectedProfileId <= 0 || GetProfileId() != expectedProfileId ||
      blockSaving || !HasRuntimeIdentity(change.expectedRuntimeIdentity)) {
    return false;
  }
  const auto life = nlohmann::json::parse(
    GetDynamicFields().GetValueDump("_skympNpcLifeGeneration"));
  if (!life.is_null() &&
      (!life.is_number_integer() || life < 0 || life > kMaxLife)) {
    throw std::runtime_error("Invalid persisted actor lifeGeneration");
  }
  if (change.expectedLifeGeneration > kMaxLife ||
      change.expectedLifeGeneration != (life.is_null() ? 0 : life.get<uint64_t>()) ||
      GetInventory().WithoutReferences().ToJson() !=
        change.expectedInventory.ToJson() ||
      GetEquipment() != change.expectedEquipment) {
    return false;
  }
  ValidateTransactionInventory(change.expectedInventory);
  ValidateTransactionInventory(change.replacementInventory);
  ValidateTransactionInventory(change.expectedEquipment.inv);
  ValidateTransactionInventory(change.replacementEquipment.inv);
  auto expectedInventory = change.expectedInventory.ToJson();
  auto replacementInventory = change.replacementInventory.ToJson();
  auto expectedEquipment = change.expectedEquipment.ToJson();
  auto replacementEquipment = change.replacementEquipment.ToJson();
  const auto namesOnly = [](auto before, auto after) {
    if (before["entries"].size() != after["entries"].size()) {
      return false;
    }
    for (size_t i = 0; i < before["entries"].size(); ++i) {
      before["entries"][i].erase("name");
      after["entries"][i].erase("name");
    }
    return before == after;
  };
  auto expectedEquipmentFields = expectedEquipment;
  auto replacementEquipmentFields = replacementEquipment;
  expectedEquipmentFields.erase("inv");
  replacementEquipmentFields.erase("inv");
  if (!namesOnly(expectedInventory, replacementInventory) ||
      !namesOnly(expectedEquipment["inv"], replacementEquipment["inv"]) ||
      expectedEquipmentFields != replacementEquipmentFields) {
    throw std::runtime_error("Equipment repair can change only entry names");
  }
  const auto identity = [](auto entry) {
    entry.erase("count");
    entry.erase("worn");
    entry.erase("wornLeft");
    return entry;
  };
  std::vector<uint32_t> used(change.expectedInventory.entries.size(), 0);
  for (size_t i = 0; i < change.expectedEquipment.inv.entries.size(); ++i) {
    const auto& before = change.expectedEquipment.inv.entries[i];
    const auto& after = change.replacementEquipment.inv.entries[i];
    bool carriedNameChanged = false;
    for (size_t j = 0; j < change.expectedInventory.entries.size(); ++j) {
      if (change.expectedInventory.entries[j].name != change.replacementInventory.entries[j].name &&
          identity(expectedInventory["entries"][j]) ==
            identity(expectedEquipment["inv"]["entries"][i])) {
        carriedNameChanged = true;
        break;
      }
    }
    if (before.name == after.name && !carriedNameChanged) {
      continue;
    }
    size_t matches = 0, matched = 0;
    for (size_t j = 0; j < change.expectedInventory.entries.size(); ++j) {
      const auto& carried = change.expectedInventory.entries[j];
      if (carried.count - used[j] >= before.count &&
          identity(expectedInventory["entries"][j]) ==
            identity(expectedEquipment["inv"]["entries"][i])) {
        ++matches;
        matched = j;
      }
    }
    if (matches != 1 ||
        change.replacementInventory.entries[matched].name != after.name) {
      throw std::runtime_error("Equipment repair must name the same carried item");
    }
    used[matched] += before.count;
  }
  if (expectedInventory == replacementInventory &&
      expectedEquipment == replacementEquipment) {
    return false;
  }
  // Thornswood #8404: the pack keeps its items' references.
  auto nextInventory =
    Inventory::KeepReferences(GetInventory(), change.replacementInventory);
  const auto heldBefore = GetInventory().References();
  auto nextEquipment = change.replacementEquipment;
  UpdateEquipmentMessage equipmentMessage;
  equipmentMessage.data = nextEquipment;
  equipmentMessage.idx = GetIdx();
  auto snapshot = GetChangeForm();
  snapshot.inv = nextInventory;
  snapshot.equipment = nextEquipment;
  snapshot.baseContainerAdded = true;
  auto world = GetParent();
  if (!world || !world->RequestPreparedSave(*this, std::move(snapshot))) {
    return false;
  }
  CommitPreparedInventoryAndEquipment(std::move(nextInventory), std::move(nextEquipment));
  NoteGainedItems(heldBefore);
  NoteLostItems(heldBefore);
  try {
    SendInventoryUpdate();
  } catch (const std::exception& error) {
    spdlog::error("Equipment repair {:x} publication failed: {}", GetFormId(), error.what());
  }
  // Refresh cached names without changing the counter. Existing viewers do
  // not re-equip; a later view/load receives the current matching record.
  try {
    for (auto listener : GetActorListeners()) {
      if (listener->GetUserId() != Networking::InvalidUserId) {
        listener->SendToUser(equipmentMessage, true);
      }
    }
  } catch (const std::exception& error) {
    spdlog::error("Equipment repair {:x} record publication failed: {}", GetFormId(), error.what());
  }
  return true;
}

void MpActor::MarkHostAuthorityReleased() noexcept
{
  // Do not rearm a dead creature until a new host accepts authority.
  pImpl->hostedAuthorityReleased = true;
  InvalidateRuntimeIdentity();
}

void MpActor::AcceptClientHost()
{
  pImpl->hostedAuthorityReleased = false;
  InvalidateRuntimeIdentity();
  if (IsDead()) RespawnWithDelay();
}

void MpActor::SetServerControlled(bool controlled)
{
  if (IsCreatedAsPlayer() || GetProfileId() >= 0 ||
      GetUserId() != Networking::InvalidUserId) {
    throw std::invalid_argument("Server authority requires an NPC, not a human character");
  }
  const bool changedOwnership = IsServerControlled() != controlled;
  if (changedOwnership) {
    LowerServerShield();
    EndServerCast();
  }
  if (controlled) pImpl->hostedAuthorityReleased = false;
  if (changedOwnership) {
    InvalidateRuntimeIdentity();
    SetPropertyValueDump("_skympServerControlled", controlled ? "true" : "false",
                         false, false);
  }
  if (changedOwnership) pImpl->serverStaggerUntil = {};
  if (!controlled) {
    pImpl->serverCombatTarget = 0;
    pImpl->serverMovementSpeed = 0;
  }
  if (controlled) {
    auto& hosters = GetParent()->hosters;
    auto it = hosters.find(GetFormId());
    if (it != hosters.end()) {
      auto form = GetParent()->LookupFormByIdNoLoad(it->second);
      hosters.erase(it);
      if (form && form->AsActor() &&
          form->AsActor()->GetUserId() != Networking::InvalidUserId) {
        HostStopMessage msg;
        msg.target = GetFormId();
        if (msg.target < 0xff000000) {
          msg.target += 0x100000000;
        }
        form->AsActor()->SendToUser(msg, true);
      }
    }
  }
  UpdateHoster(0);
  if (changedOwnership) {
    const auto message = CreatePropertyMessage_(
      this, "serverNpcHealth", controlled ? "true" : "false");
    SendServerStateToObservers(message, true);
  }
  // Thornswood #9055. Server control decides whom it may be paired with
  // (MayPair): taken, it leaves the other server NPCs around it; given
  // back, it joins them now, not at its next step into another cell.
  if (controlled || changedOwnership) {
    ForceSubscriptionsUpdate();
  }
  if (controlled) {
    if (changedOwnership) {
      NetSendChangeValues(
        GetActorValues(), std::vector<espm::ActorValue>{ espm::ActorValue::Health });
    }
  }
  if (changedOwnership && IsDead()) {
    RespawnWithDelay();
  }
}

// Thornswood #7312. A named movement type that is not a readable MOVT counts
// as none. Until 30 Nov 2026 every server NPC was sent "Walking"
// whatever its speed, so a chase or a flight played as a walk in every game,
// and the speed was bounded at 300, below a person's run (370).
MpActor::ServerMovementSpeeds MpActor::GetServerMovementSpeeds() const
{
  const auto raceId = GetRaceId();
  // THORNSWOOD (Thornswood #9919). SpeedMult is a percentage, 100 as the
  // race moves, and what a script holds on it (a frost spell's slow) counts
  // here. None below nothing: the actor stands.
  const auto scaled = [&](ServerMovementSpeeds speeds) {
    const float mult =
      std::max(0.f, 1.f + GetHeldValueDelta(espm::ActorValue::SpeedMult) / 100.f);
    speeds.walk *= mult;
    speeds.run *= mult;
    return speeds;
  };
  if (pImpl->serverMovementSpeeds &&
      pImpl->serverMovementSpeeds->first == raceId) {
    return scaled(pImpl->serverMovementSpeeds->second);
  }
  auto world = GetParent();
  if (!world || !world->HasEspm()) {
    throw std::runtime_error("NPC movement speeds need the plugins");
  }
  auto& browser = world->GetEspm().GetBrowser();
  auto& cache = world->GetEspmCache();
  const auto movementType = [&](uint32_t id) {
    return id ? espm::Convert<espm::MOVT>(browser.LookupById(id).rec) : nullptr;
  };
  const espm::MOVT *walkType = nullptr, *runType = nullptr;
  const auto raceLookup = browser.LookupById(raceId);
  if (const auto race = espm::Convert<espm::RACE>(raceLookup.rec)) {
    const auto data = race->GetData(cache);
    if (data.walkMovementType) {
      walkType = movementType(raceLookup.ToGlobalId(data.walkMovementType));
    }
    if (data.runMovementType) {
      runType = movementType(raceLookup.ToGlobalId(data.runMovementType));
    }
  }
  if (!walkType || !runType) {
    // The Default Object Manager's DNAM: pairs of a four letter key and a
    // form id. Each file's DOBJ sets only the keys it names, the rest are
    // zero (Update.esm names 10 of its 363, Dragonborn.esm 27 of 346), and
    // the game keeps the last value each key was given in load order. So the
    // winning record alone has no DMWL or DMRN: Skyrim.esm's gives them.
    constexpr uint32_t kDefaultObjectManager = 0x31;
    const auto versions = browser.LookupByIdAll(kDefaultObjectManager);
    for (auto it = versions.rbegin(); it != versions.rend(); ++it) {
      const auto& defaults = *it;
      if (!defaults.rec || !(defaults.rec->GetType() == "DOBJ")) continue;
      espm::IterateFields_(
        defaults.rec,
        [&](const char* type, uint32_t size, const char* data) {
          if (std::memcmp(type, "DNAM", 4)) return;
          for (uint32_t i = 0; i + 8 <= size; i += 8) {
            uint32_t id = 0;
            std::memcpy(&id, data + i + 4, 4);
            if (!walkType && !std::memcmp(data + i, "DMWL", 4)) {
              walkType = movementType(defaults.ToGlobalId(id));
            } else if (!runType && !std::memcmp(data + i, "DMRN", 4)) {
              runType = movementType(defaults.ToGlobalId(id));
            }
          }
        },
        cache);
      if (walkType && runType) break;
    }
  }
  if (!walkType || !runType) {
    throw std::runtime_error("NPC race has no readable movement type");
  }
  // A movement type that does not move forward (0) leaves the NPC standing.
  ServerMovementSpeeds speeds;
  speeds.walk = walkType->GetData(cache).forwardWalk;
  speeds.run = runType->GetData(cache).forwardRun;
  if (!std::isfinite(speeds.walk) || !std::isfinite(speeds.run) ||
      speeds.walk < 0 || speeds.run < 0) {
    throw std::runtime_error("NPC movement type has invalid forward speeds");
  }
  pImpl->serverMovementSpeeds = std::make_pair(raceId, speeds);
  return scaled(speeds);
}

void MpActor::UpdateServerMovement(const NiPoint3& pos, const NiPoint3& angle,
                                  float speed, float direction)
{
  if (!IsServerControlled() || IsDead() || IsDisabled()) {
    throw std::invalid_argument("Movement requires an active server controlled NPC");
  }
  if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
      !std::isfinite(angle.x) || !std::isfinite(angle.y) || !std::isfinite(angle.z) ||
      !std::isfinite(speed) || speed < 0 || !std::isfinite(direction) ||
      (pos - GetPos()).Length() > 4096) {
    throw std::invalid_argument("Invalid NPC movement; use a bounded local route");
  }
  if (IsServerNpcStaggered() || IsFrozen())
    return;
  const auto speeds =
    speed > 0 ? GetServerMovementSpeeds() : ServerMovementSpeeds{};
  if (speed > speeds.run) {
    throw std::invalid_argument("NPC movement faster than its run");
  }
  // Thornswood #10588. It turns to whoever it fights where it stands.
  if (IsRooted()) {
    speed = 0.f;
  } else if (pos != GetPos()) {
    SetPos(pos, SetPosMode::CalledByServerMovement);
  }
  if (angle != GetAngle()) {
    SetAngle(angle, SetAngleMode::CalledByServerMovement);
  }
  pImpl->serverMovementSpeed = speed;
  pImpl->serverMovementRunning = speed > speeds.walk;
  pImpl->serverMovementDirection = speed > 0 ? direction : 0.f;
  SendServerStateToObservers(GetServerMovementMessage(), false);
}

void MpActor::StopServerMovement()
{
  if (!IsServerControlled()) {
    throw std::invalid_argument("Stopping movement requires server NPC authority");
  }
  pImpl->serverMovementSpeed = 0;
  pImpl->serverCombatTarget = 0;
  SendServerStateToObservers(GetServerMovementMessage(), true);
}

UpdateMovementMessage MpActor::GetServerMovementMessage() const
{
  const auto& pos = GetPos();
  const auto& angle = GetAngle();
  UpdateMovementMessage msg;
  msg.idx = idx;
  msg.data.worldOrCell = GetCellOrWorld().ToFormId(GetParent()->espmFiles);
  msg.data.pos = { pos.x, pos.y, pos.z };
  msg.data.rot = { angle.x, angle.y, angle.z };
  msg.data.healthPercentage = GetActorValues().healthPercentage;
  msg.data.speed = IsDead() || IsDisabled() ? 0 : pImpl->serverMovementSpeed;
  msg.data.runMode = msg.data.speed <= 0 ? "Standing"
    : pImpl->serverMovementRunning      ? "Running"
                                        : "Walking";
  msg.data.direction =
    msg.data.speed > 0 ? pImpl->serverMovementDirection : 0.f;
  msg.data.isDead = IsDead();
  msg.data.isWeapDrawn = IsWeaponDrawn();
  msg.data.isInJumpState = GetAnimationVariableBool("bInJumpState");
  msg.data.isSneaking = GetAnimationVariableBool("IsSneaking");
  msg.data.isBlocking = GetAnimationVariableBool("IsBlocking");
  return msg;
}

namespace {
// How long an NPC the server runs remembers who hurt it.
constexpr auto kServerCombatMemory = std::chrono::seconds(30);
}

uint32_t MpActor::GetServerCombatTarget() const
{
  return IsServerControlled() ? GetFightTarget() : 0;
}

uint32_t MpActor::GetFightTarget() const
{
  if (!GetParent() || IsDead() || IsDisabled() ||
      std::chrono::steady_clock::now() >= pImpl->serverCombatUntil) return 0;
  const auto form = GetParent()->LookupFormByIdNoLoad(pImpl->serverCombatTarget);
  const auto target = form ? form->AsActor() : nullptr;
  if (!target || target->IsDead() || target->IsDisabled() ||
      target->GetCellOrWorld() != GetCellOrWorld() ||
      (target->GetPos() - GetPos()).Length() > 4096 ||
      (target->IsCreatedAsPlayer() && target->GetUserId() == Networking::InvalidUserId)) return 0;
  return target->GetFormId();
}

void MpActor::RecordServerCombatTarget(uint32_t targetId)
{
  if (targetId == GetFormId() || IsDead()) return;
  EndSpellHold(SpellHolds::Kind::Calm);
  const bool begins = GetFightTarget() == 0;
  pImpl->serverCombatTarget = targetId;
  pImpl->serverCombatUntil = std::chrono::steady_clock::now() + kServerCombatMemory;
  if (begins && GetParent()) {
    GetParent()->GetMagicEffectScripts().OnFightBegins(GetFormId());
  }
}

void MpActor::ForgetServerCombatTarget()
{
  pImpl->serverCombatTarget = 0;
}

std::chrono::milliseconds MpActor::GetServerCombatTargetAge() const
{
  if (!GetServerCombatTarget()) return std::chrono::milliseconds(0);
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::steady_clock::now() -
    (pImpl->serverCombatUntil - kServerCombatMemory));
}

// Thornswood #6720. A server NPC's weapon comes out before its first swing,
// as a game actor's does. Until 27 Nov 2026 the swing itself set the weapon
// drawn, after its damage, so every game was sent the attack event while it
// still showed the weapon sheathed, and the movement that drew it came on the
// next step: the first blow of each fight landed with no swing to see. The
// draw goes to every observer reliably, ahead of any swing, and the time it
// was sent paces the first swing (ActionListener::ServerNpcAttack).
void MpActor::DrawServerWeapon(std::chrono::steady_clock::time_point at)
{
  if (!IsServerControlled() || IsDead() || IsDisabled()) {
    throw std::invalid_argument("Drawing a weapon requires a living server NPC");
  }
  SetAnimationVariableBool(AnimationVariableBool::kVariable__skymp_isWeapDrawn, true);
  pImpl->serverWeaponDrawnAt = at;
  SendServerStateToObservers(GetServerMovementMessage(), true);
}

std::chrono::steady_clock::time_point MpActor::GetServerWeaponDrawnAt() const
{
  return pImpl->serverWeaponDrawnAt;
}

// Thornswood #7312. Until 30 Nov 2026 nothing put a server NPC's weapon away:
// the draw before its first swing (DrawServerWeapon) was the only write, and
// every movement message carries the flag, so after one fight it wandered
// with its weapon out in every game. The gamemode calls this when the fight
// or the flight ends; the next fight draws again before its first swing.
void MpActor::SheatheServerWeapon()
{
  if (!IsServerControlled() || IsDead() || IsDisabled()) {
    throw std::invalid_argument("Sheathing a weapon requires a living server NPC");
  }
  if (!IsWeaponDrawn()) return;
  LowerServerShield();
  EndServerCast();
  SetAnimationVariableBool(AnimationVariableBool::kVariable__skymp_isWeapDrawn, false);
  SendServerStateToObservers(GetServerMovementMessage(), true);
}

bool MpActor::IsServerNpcStaggered() const
{
  return IsServerControlled() && !IsDead() && !IsDisabled() &&
    std::chrono::steady_clock::now() < pImpl->serverStaggerUntil;
}

void MpActor::LowerServerShield()
{
  if (!IsServerControlled() || !IsBlockActive()) return;
  SetIsBlockActive(false);
  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsBlocking, false);
}

// Thornswood #10552. Until 28 Dec 2026 no server NPC ever blocked: an NPC
// with a shield took every blow as if it had none. A person's block reaches
// other games in the movement message (isBlocking, which movementApply.ts
// plays as BlockStart and BlockStop) and the damage in SetIsBlockActive; an
// NPC's goes the same two ways.
bool MpActor::SetServerBlocking(bool up)
{
  if (!IsServerControlled() || IsDead() || IsDisabled()) {
    throw std::invalid_argument("Blocking requires a living server NPC");
  }
  if (up == IsBlockActive()) return up;
  if (!up) {
    LowerServerShield();
  } else {
    // Not in the middle of a swing: the shield comes up once it is over.
    if (!IsWeaponDrawn() || IsServerNpcStaggered() || IsFrozen() ||
        !GetEquippedShield()[0] ||
        GetParent()->GetTimerNow() < pImpl->serverSwingEnd) {
      return false;
    }
    SetIsBlockActive(true);
    SetAnimationVariableBool(AnimationVariableBool::kVariable_IsBlocking, true);
  }
  SendServerStateToObservers(GetServerMovementMessage(), true);
  return up;
}

bool MpActor::StaggerServerNpc()
{
  if (!IsServerControlled() || IsCreatedAsPlayer() || GetProfileId() >= 0 ||
      IsDead() || IsDisabled()) return false;
  pImpl->serverStaggerUntil = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  // A stagger breaks the swing: its blow does not land, and the next
  // swing waits for the stagger, not for the broken one's end.
  ++pImpl->serverSwing;
  pImpl->serverSwingEnd = {};
  pImpl->serverSwingFirstHit = {};
  LowerServerShield();
  EndServerCast();
  pImpl->serverMovementSpeed = 0;
  pImpl->serverMovementRunning = false;
  SendServerStateToObservers(GetServerMovementMessage(), true);
  const auto last = GetLastAnimEvent();
  AnimationData animation;
  animation.animEventName = "staggerStart";
  animation.numChanges = last ? last->numChanges + 1 : 1;
  SetLastAnimEvent(animation);
  UpdateAnimationMessage message;
  message.idx = GetIdx();
  message.data = animation;
  SendServerStateToObservers(message, true);
  return true;
}

void MpActor::HoldBySpell(SpellHolds::Kind kind, uint32_t causerId,
                          std::chrono::milliseconds time, uint32_t sourceId,
                          uint32_t effectId)
{
  using Kind = SpellHolds::Kind;
  if (IsDead() || time.count() <= 0) {
    return;
  }
  const bool mood = SpellHolds::IsMood(kind);
  if (mood) {
    if (const auto last = GetMood(); last && last->kind != kind) {
      EndSpellHold(last->kind);
    }
  }
  if (kind == Kind::Rally) {
    EndSpellHold(Kind::Fear);
  }

  auto& world = *GetParent();
  const auto now = world.GetTimerNow();
  const bool wasFrozen = IsFrozen();
  const bool wasInvisible = IsInvisible();
  const bool wasRooted = IsRooted();
  const auto id = ++pImpl->lastSpellHoldId;
  pImpl->spellHolds.at(static_cast<size_t>(kind)) =
    SpellHolds::Hold{ kind, causerId, now + time, id, sourceId, effectId };
  world.SetEffectTimer(time).Then([&world, formId = GetFormId(), kind,
                                   id](Viet::Void) {
    const auto form = world.LookupFormByIdNoLoad(formId);
    const auto actor = form ? form->AsActor() : nullptr;
    if (!actor) {
      return;
    }
    const auto& hold = actor->pImpl->spellHolds.at(static_cast<size_t>(kind));
    if (hold && hold->id == id) {
      actor->EndSpellHold(kind);
    }
  });

  if (mood) {
    // Whom it fought before is no longer why it fights, runs or stands.
    pImpl->serverCombatTarget = 0;
  }
  if (kind == Kind::Frozen) {
    for (size_t hand = 0; hand < pImpl->spellStreams.size(); ++hand) {
      EndSpellStream(hand, now);
      EndSelfHealing(hand, 0, now);
    }
    if (!wasFrozen) {
      SendMessageToActorListeners(
        CreatePropertyMessage_(this, "isFrozen", "true"), true);
    }
  }
  if (kind == Kind::Invisible && !wasInvisible) {
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isInvisible", "true"), true);
  }
  if (kind == Kind::Rooted && !wasRooted) {
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isRooted", "true"), true);
    if (IsServerControlled() && !IsDisabled()) {
      pImpl->serverMovementSpeed = 0;
      pImpl->serverMovementRunning = false;
      SendServerStateToObservers(GetServerMovementMessage(), true);
    }
  }
  if (IsServerControlled() && !IsDisabled() &&
      (mood || kind == Kind::Frozen)) {
    BreakServerSwing();
  }
}

void MpActor::BreakServerSwing()
{
  const bool swinging = GetParent()->GetTimerNow() < pImpl->serverSwingEnd;
  ++pImpl->serverSwing;
  pImpl->serverSwingEnd = {};
  pImpl->serverSwingFirstHit = {};
  LowerServerShield();
  pImpl->serverMovementSpeed = 0;
  pImpl->serverMovementRunning = false;
  SendServerStateToObservers(GetServerMovementMessage(), true);
  if (EndServerCast() || !swinging) {
    return;
  }
  // The game's own event for an attack that ends before its blow.
  const auto last = GetLastAnimEvent();
  AnimationData animation;
  animation.animEventName = "attackStop";
  animation.numChanges = last ? last->numChanges + 1 : 1;
  SetLastAnimEvent(animation);
  UpdateAnimationMessage message;
  message.idx = GetIdx();
  message.data = animation;
  SendServerStateToObservers(message, true);
}

std::optional<SpellHolds::Hold> MpActor::GetSpellHold(
  SpellHolds::Kind kind) const
{
  return pImpl->spellHolds.at(static_cast<size_t>(kind));
}

std::optional<SpellHolds::Hold> MpActor::GetMood() const
{
  for (const auto& hold : pImpl->spellHolds) {
    if (hold && SpellHolds::IsMood(hold->kind)) {
      return hold;
    }
  }
  return std::nullopt;
}

bool MpActor::IsFrozen() const
{
  return GetSpellHold(SpellHolds::Kind::Frozen).has_value();
}

bool MpActor::IsRooted() const
{
  return GetSpellHold(SpellHolds::Kind::Rooted).has_value();
}

bool MpActor::IsInvisible() const
{
  return GetSpellHold(SpellHolds::Kind::Invisible).has_value();
}

void MpActor::EndSpellHold(SpellHolds::Kind kind)
{
  auto& hold = pImpl->spellHolds.at(static_cast<size_t>(kind));
  if (!hold) {
    return;
  }
  hold.reset();
  if (kind == SpellHolds::Kind::Frozen) {
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isFrozen", "false"), true);
  }
  if (kind == SpellHolds::Kind::Invisible) {
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isInvisible", "false"), true);
  }
  if (kind == SpellHolds::Kind::Rooted) {
    SendMessageToActorListeners(
      CreatePropertyMessage_(this, "isRooted", "false"), true);
  }
}

uint64_t MpActor::BeginServerSwing(
  std::chrono::system_clock::time_point end,
  std::chrono::system_clock::time_point firstHit)
{
  // Thornswood #10550. A strike, a shot or a cast is seen.
  EndSpellHold(SpellHolds::Kind::Invisible);
  pImpl->serverSwingEnd = end;
  pImpl->serverSwingFirstHit = firstHit;
  return ++pImpl->serverSwing;
}

bool MpActor::IsServerSwingCurrent(uint64_t swing) const
{
  return swing == pImpl->serverSwing && IsServerControlled() && !IsDead() &&
    !IsDisabled() && !IsServerNpcStaggered() && !IsFrozen();
}

std::chrono::system_clock::time_point MpActor::GetServerSwingEnd() const
{
  return pImpl->serverSwingEnd;
}

std::chrono::system_clock::time_point MpActor::GetServerSwingFirstHit() const
{
  return pImpl->serverSwingFirstHit;
}

void MpActor::NoteServerShot(uint32_t weaponId,
                             std::chrono::system_clock::time_point until)
{
  const auto now = GetParent()->GetTimerNow();
  auto& shots = pImpl->serverShots;
  shots.erase(std::remove_if(shots.begin(), shots.end(),
                             [&](const auto& s) { return s.second < now; }),
              shots.end());
  shots.emplace_back(weaponId, until);
}

bool MpActor::TakeServerShot(uint32_t weaponId)
{
  const auto now = GetParent()->GetTimerNow();
  auto& shots = pImpl->serverShots;
  const auto shot =
    std::find_if(shots.begin(), shots.end(), [&](const auto& s) {
      return s.first == weaponId && s.second >= now;
    });
  if (shot == shots.end()) return false;
  shots.erase(shot);
  return true;
}

void MpActor::SetServerCast(const std::optional<ServerCast>& cast)
{
  pImpl->serverCast = cast;
}

bool MpActor::EndServerCast(uint64_t swing)
{
  if (!pImpl->serverCast || (swing && pImpl->serverCast->swing != swing)) {
    return false;
  }
  const auto cast = *pImpl->serverCast;
  pImpl->serverCast.reset();
  if (cast.isStreaming) {
    EndSpellStream(cast.hand, GetParent()->GetTimerNow());
    SpellCastMessage stop;
    stop.data.caster = GetFormId();
    stop.data.spell = cast.spellId;
    stop.data.castingSource = static_cast<int32_t>(cast.hand);
    stop.data.interruptCast = true;
    PublishServerCast(stop);
  }
  const auto last = GetLastAnimEvent();
  AnimationData animation;
  animation.animEventName = cast.stopEvent;
  animation.numChanges = last ? last->numChanges + 1 : 1;
  PublishServerAttackAnimation(animation);
  return true;
}

void MpActor::PublishServerCast(const SpellCastMessage& cast)
{
  if (IsServerControlled()) {
    SendServerStateToObservers(cast, true);
  }
}

void MpActor::PublishServerAttackAnimation(const AnimationData& animation)
{
  if (!IsServerControlled() || IsDead() || IsDisabled() || !IsWeaponDrawn()) return;
  // Somebody who comes near later gets the last event, but not a shot: that
  // arrow is long gone (Thornswood #10192).
  AnimationData kept = animation;
  kept.aimedAt.reset();
  SetLastAnimEvent(kept);
  UpdateAnimationMessage message;
  message.idx = GetIdx();
  message.data = animation;
  SendServerStateToObservers(message, true);
}

// Thornswood #9034. A server NPC's state reached each game only as its
// movement message, so nothing could show it sitting in a chair, lying in a
// bed or working at a station. Every game already plays a person's idles and
// furniture animations on their actor from UpdateAnimationMessage, and a
// late observer gets the last one in CreateActorMessage, played at once
// (animation.ts, animOverridesLowerCase), so a server NPC's goes the same way.
// The gamemode stands it at the furniture's seat before the enter, and plays
// the exit before it moves on.
void MpActor::PlayServerIdle(const std::string& animEventName)
{
  if (!IsServerControlled() || IsDead() || IsDisabled()) {
    throw std::invalid_argument("An idle needs a living server NPC");
  }
  if (IsWeaponDrawn()) {
    throw std::invalid_argument("An idle needs the NPC's weapon away");
  }
  if (GetServerMovementMessage().data.speed != 0) {
    throw std::invalid_argument("An idle needs the NPC standing still");
  }
  if (animEventName.empty() || animEventName.size() > 64 ||
      !std::all_of(animEventName.begin(), animEventName.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_';
      })) {
    throw std::invalid_argument(
      "An animation event name is 1 to 64 letters, digits or underscores");
  }
  const auto last = GetLastAnimEvent();
  AnimationData animation;
  animation.animEventName = animEventName;
  animation.numChanges = last ? last->numChanges + 1 : 1;
  SetLastAnimEvent(animation);
  UpdateAnimationMessage message;
  message.idx = GetIdx();
  message.data = animation;
  SendServerStateToObservers(message, true);
}

void MpActor::IncreaseBlockCount() noexcept
{
  ++pImpl->blockActiveCount;
}

void MpActor::ResetBlockCount() noexcept
{
  pImpl->blockActiveCount = 0;
}

uint32_t MpActor::GetBlockCount() const noexcept
{
  return pImpl->blockActiveCount;
}

bool MpActor::GetConsoleCommandsAllowedFlag() const
{
  return GetChangeForm().consoleCommandsAllowed;
}

void MpActor::SetConsoleCommandsAllowedFlag(bool newValue)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.consoleCommandsAllowed = newValue;
  });
}

namespace {
bool IsBowOrCrossbow(const espm::WEAP::DNAM* dnam)
{
  return dnam &&
    (dnam->animType == espm::WEAP::AnimType::Bow ||
     dnam->animType == espm::WEAP::AnimType::Crossbow);
}
}

Inventory::Entry MpActor::FindBestWeapon(WeaponChoice choice) const
{
  Inventory::Entry bestEntry;
  if (!GetParent() || !GetParent()->HasEspm()) {
    return bestEntry;
  }
  auto& browser = GetParent()->GetEspm().GetBrowser();
  auto& cache = GetParent()->GetEspmCache();
  int16_t bestDamage = -1;
  for (auto& entry : GetInventory().entries) {
    if (!entry.baseId) {
      continue;
    }
    const auto weap =
      espm::Convert<espm::WEAP>(browser.LookupById(entry.baseId).rec);
    if (!weap) {
      continue;
    }
    const auto data = weap->GetData(cache);
    if (choice == WeaponChoice::Melee &&
        (!data.weapDNAM || IsBowOrCrossbow(data.weapDNAM) ||
         data.weapDNAM->animType == espm::WEAP::AnimType::Staff)) {
      continue;
    }
    if (!bestEntry.count || data.weapData->damage > bestDamage) {
      bestEntry = entry;
      bestDamage = data.weapData->damage;
    }
  }
  return bestEntry;
}

Inventory::Entry MpActor::FindBestAmmo(uint32_t weaponId) const
{
  Inventory::Entry bestAmmo;
  if (!GetParent() || !GetParent()->HasEspm()) {
    return bestAmmo;
  }
  auto& browser = GetParent()->GetEspm().GetBrowser();
  auto& cache = GetParent()->GetEspmCache();
  const auto bow = espm::Convert<espm::WEAP>(browser.LookupById(weaponId).rec);
  const auto dnam = bow ? bow->GetData(cache).weapDNAM : nullptr;
  if (!IsBowOrCrossbow(dnam)) {
    return bestAmmo;
  }
  const bool isCrossbow = dnam->animType == espm::WEAP::AnimType::Crossbow;
  float bestDamage = 0.f;
  for (auto& entry : GetInventory().entries) {
    const auto ammo =
      espm::Convert<espm::AMMO>(browser.LookupById(entry.baseId).rec);
    if (!ammo || !entry.count) continue;
    const auto data = ammo->GetData(cache);
    if (data.isBolt != isCrossbow || !data.projectile) continue;
    if (!bestAmmo.count || data.damage > bestDamage) {
      bestAmmo = entry;
      bestDamage = data.damage;
    }
  }
  return bestAmmo;
}

void MpActor::EquipBestWeapon(WeaponChoice choice)
{
  if (!GetParent()->HasEspm()) {
    return;
  }

  const Equipment eq = GetEquipment();

  Equipment newEq;
  newEq.numChanges = eq.numChanges + 1;
  for (auto& entry : eq.inv.entries) {
    bool isEquipped = entry.GetWorn() != Inventory::Worn::None;
    bool isWeap =
      espm::GetRecordType(entry.baseId, GetParent()) == espm::WEAP::kType;
    if (isEquipped && isWeap) {
      continue;
    }
    if (isEquipped && !IsCreatedAsPlayer() &&
        espm::GetRecordType(entry.baseId, GetParent()) == espm::AMMO::kType) {
      continue;
    }
    newEq.inv.AddItems({ entry });
  }

  auto bestEntry = FindBestWeapon(choice);
  if (bestEntry.count > 0) {
    bestEntry.SetWorn(Inventory::Worn::Right);
    newEq.inv.AddItems({ bestEntry });
  }

  // THORNSWOOD (Thornswood #10192). An NPC with a bow or a crossbow wears the
  // best arrows or bolts it carries for it. An NPC's arrows come with its
  // record's items, not its outfit, so until 23 Dec 2026 they lay in its pack
  // and nothing put them on: no game's copy of the archer had an arrow to put
  // on the string, and a shot counted no arrow's damage (ShotAmmo).
  if (!IsCreatedAsPlayer() && bestEntry.count > 0) {
    auto bestAmmo = FindBestAmmo(bestEntry.baseId);
    if (bestAmmo.count > 0) {
      bestAmmo.SetWorn(Inventory::Worn::Right);
      newEq.inv.AddItems({ bestAmmo });
    }
  }

  SetEquipment(newEq);

  UpdateEquipmentMessage msg;
  msg.data = newEq;
  msg.idx = GetIdx();
  // Once to each person near it (Thornswood #6252). A plain loop, not
  // SendMessageToActorListeners: this runs from Init (EquipBestWeapon), before
  // the form is in the world, where that one's lookup of the form would load
  // it again and come back here.
  for (auto listener : GetActorListeners()) {
    if (listener->GetUserId() != Networking::InvalidUserId) {
      listener->SendToUser(msg, true);
    }
  }
}

void MpActor::ReplaceEquipment(Equipment newEquipment)
{
  newEquipment.numChanges = GetEquipment().numChanges + 1;
  SetEquipment(newEquipment);
  PublishEquipment();
}

void MpActor::PublishEquipment()
{
  UpdateEquipmentMessage msg;
  msg.data = GetEquipment();
  msg.idx = GetIdx();
  // Once to each person near it (Thornswood #6252). A plain loop, not
  // SendMessageToActorListeners: this runs from Init (EquipBestWeapon), before
  // the form is in the world, where that one's lookup of the form would load
  // it again and come back here.
  for (auto listener : GetActorListeners()) {
    if (listener->GetUserId() != Networking::InvalidUserId) {
      listener->SendToUser(msg, true);
    }
  }
}

bool MpActor::DropWornPiecesThePackLacks(Equipment& equipment,
                                         const Inventory& pack)
{
  std::unordered_map<uint32_t, uint64_t> unitsLeft;
  for (const auto& entry : pack.entries) {
    unitsLeft[entry.baseId] += entry.count;
  }
  std::vector<Inventory::Entry> kept;
  kept.reserve(equipment.inv.entries.size());
  bool dropped = false;
  for (const auto& entry : equipment.inv.entries) {
    if (entry.count > 0 && entry.GetWorn() != Inventory::Worn::None) {
      auto it = unitsLeft.find(entry.baseId);
      if (it == unitsLeft.end() || it->second == 0) {
        dropped = true;
        continue;
      }
      --it->second;
    }
    kept.push_back(entry);
  }
  if (dropped) {
    equipment.inv.entries = std::move(kept);
    ++equipment.numChanges;
  }
  return dropped;
}

bool MpActor::RenameEquipment(const Equipment& renamed)
{
  const Equipment& current = GetEquipment();
  if (renamed.inv.entries.size() != current.inv.entries.size() ||
      renamed.leftSpell != current.leftSpell ||
      renamed.rightSpell != current.rightSpell ||
      renamed.voiceSpell != current.voiceSpell ||
      renamed.instantSpell != current.instantSpell) {
    return false;
  }

  Equipment next = current;
  for (size_t i = 0; i < next.inv.entries.size(); ++i) {
    Inventory::Entry asRenamed = current.inv.entries[i];
    asRenamed.name = renamed.inv.entries[i].name;
    if (asRenamed != renamed.inv.entries[i]) {
      return false;
    }
    next.inv.entries[i].name = renamed.inv.entries[i].name;
  }

  if (next != current) {
    SetEquipment(next);
  }
  return true;
}

void MpActor::AddSpell(const uint32_t spellId)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.learnedSpells.LearnSpell(spellId);
  });
}

void MpActor::LearnEnchantments(const std::vector<uint32_t>& effectIds)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.learnedEnchantments.insert(effectIds.begin(), effectIds.end());
  });
}

std::set<uint32_t> MpActor::GetLearnedEnchantments() const
{
  return ChangeForm().learnedEnchantments;
}

void MpActor::RemoveSpell(const uint32_t spellId)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.learnedSpells.ForgetSpell(spellId);
  });
}

void MpActor::SetLastAnimEvent(
  const std::optional<AnimationData>& animationData)
{
  pImpl->animationData = animationData;
}

std::optional<AnimationData> MpActor::GetLastAnimEvent() const
{
  return pImpl->animationData;
}

void MpActor::SetBenchStock(std::optional<BenchStock> stock)
{
  const bool wasOpen = pImpl->benchStock && pImpl->benchStock->open;
  if (wasOpen) {
    for (auto container : GetOpenBenchStock(pImpl->benchStock->workbenchId)) {
      container->SetBenchStockReader(GetFormId(), false);
    }
  }
  pImpl->benchStock = std::move(stock);
  if (pImpl->benchStock) {
    pImpl->benchStock->open = false;
  }
  if (wasOpen) {
    SendInventoryUpdate();
  }
}

const std::optional<MpActor::BenchStock>& MpActor::GetBenchStock() const
{
  return pImpl->benchStock;
}

bool MpActor::OpenBenchStock(uint32_t workbenchId)
{
  auto& stock = pImpl->benchStock;
  if (!stock) {
    return false;
  }
  if (stock->workbenchId != workbenchId) {
    SetBenchStock(std::nullopt);
    return false;
  }
  stock->open = true;
  for (auto container : GetOpenBenchStock(workbenchId)) {
    container->SetBenchStockReader(GetFormId(), true);
  }
  spdlog::info("MpActor::OpenBenchStock - actor {:#x} took bench {:#x}, "
               "which may draw from {} container(s)",
               GetFormId(), workbenchId, stock->containerIds.size());

  /*
    THE PACK WITH THE STOCK GOES FIRST. The inventory an actor is sent is
    deferred to the end of the tick (SendInventoryUpdate), and the message
    that opens the bench (SendOpenContainer) is not, so a deferred one would
    reach the client after the crafting menu had opened, and the client
    applies no inventory while that menu is open. So the pack with the stock
    in it is sent now, before the caller opens the bench. The deferred one is
    replaced as well, with the same pack, so nothing queued earlier in this
    tick without the stock lands after it.
  */
  SendInventoryUpdate();
  if (GetUserId() != Networking::InvalidUserId) {
    SetInventoryMessage message;
    message.inventory = GetInventoryWithBenchStock();
    SendToUser(message, true);
  }
  return true;
}

void MpActor::CloseBenchStock(uint32_t workbenchId)
{
  if (pImpl->benchStock && pImpl->benchStock->workbenchId == workbenchId) {
    SetBenchStock(std::nullopt);
  }
}

std::vector<MpObjectReference*> MpActor::GetOpenBenchStock(
  uint32_t workbenchId)
{
  std::vector<MpObjectReference*> res;
  auto& stock = pImpl->benchStock;
  auto worldState = GetParent();
  if (!stock || !stock->open || stock->workbenchId != workbenchId ||
      !worldState) {
    return res;
  }
  for (uint32_t id : stock->containerIds) {
    auto& form = worldState->LookupFormById(id);
    auto refr = form ? form->AsObjectReference() : nullptr;
    if (!refr || refr->IsDeleted() || refr->IsDisabled() || refr == this) {
      continue;
    }
    res.push_back(refr);
  }
  return res;
}

Inventory MpActor::GetInventoryWithBenchStock()
{
  Inventory res = GetInventory();
  if (!pImpl->benchStock || !pImpl->benchStock->open) {
    return res;
  }
  for (auto container : GetOpenBenchStock(pImpl->benchStock->workbenchId)) {
    for (const auto& entry : container->GetInventory().entries) {
      // Thornswood #3163: a stack that differs from the plain item only in
      // its name is one a craft can take (CraftService's PlanInputs), food
      // carrying its days left in a chest above all, so it is shown too.
      Inventory::Entry unnamed = entry;
      unnamed.name.reset();
      unnamed.owner.reset(); // Thornswood #9080, as TakeableCount
      if (!entry.count ||
          !unnamed.EqualExceptCount(Inventory::Entry(entry.baseId, 1))) {
        continue;
      }
      std::vector<Inventory::Entry> one = { entry };
      if (res.CanAddItems(one)) {
        res.AddItems(one);
      }
    }
  }
  return res;
}

void MpActor::SetRaceMenuOpen(bool isOpen)
{
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.isRaceMenuOpen = isOpen; });
}

namespace {
void UnsubscribeOtherListeners(MpActor& actor)
{
  std::vector<MpObjectReference*> others;
  // Objects stay paired: they were sent nothing, and a later refresh must
  // not send them a second CreateActor. Only actor listeners are kept.
  for (MpActor* listener : actor.GetActorListeners()) {
    if (listener != &actor) {
      others.push_back(listener);
    }
  }
  for (MpObjectReference* listener : others) {
    MpObjectReference::Unsubscribe(&actor, listener);
  }
}
}

void MpActor::SetAppearance(const Appearance* newAppearance)
{
  std::string dump;
  if (newAppearance) {
    dump = newAppearance->ToJson();
  }
  const bool willHaveAppearance = !dump.empty();
  const bool wasPublished = ShouldPublishToOtherClients();
  const bool willBePublished = ShouldPublishToOtherClients(willHaveAppearance);

  // Unsubscribe while this actor is still published, so each neighbour gets
  // one DestroyActor. The onUnsubscribe guard blocks a later second send.
  if (wasPublished && !willBePublished) {
    UnsubscribeOtherListeners(*this);
  }

  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.appearanceDump = dump;
  });
  if (GetParent() && !GetParent()->GetPlayerBaseOverrides().empty()) {
    RefreshPlayerBase();
  }

  // While hidden, other actors were never recorded as listeners.
  // ForceSubscriptionsUpdate adds those pairs and sends CreateActor once.
  if (!wasPublished && ShouldPublishToOtherClients()) {
    ForceSubscriptionsUpdate();
  }
}

void MpActor::StartBoundWeapon(size_t hand, uint32_t formId,
                               std::chrono::system_clock::time_point until)
{
  if (hand < pImpl->boundWeapons.size() && formId) {
    pImpl->boundWeapons[hand] = { formId, until, false };
  }
}

bool MpActor::MatchesBoundWeapon(
  const Inventory::Entry& entry, std::chrono::system_clock::time_point now) const
{
  const auto worn = entry.GetWorn();
  if (entry.count == 0 || worn == Inventory::Worn::None) {
    return false;
  }
  const size_t hand = worn == Inventory::Worn::Left ? 0 : 1;
  const auto& bound = pImpl->boundWeapons[hand];
  return bound.formId == entry.baseId && now < bound.until;
}

void MpActor::ReadBoundWeaponEquipment(
  const Inventory& equipment, std::chrono::system_clock::time_point now)
{
  for (size_t hand = 0; hand < pImpl->boundWeapons.size(); ++hand) {
    auto& bound = pImpl->boundWeapons[hand];
    if (!bound.formId || now >= bound.until) {
      bound = {};
      continue;
    }
    const auto worn = hand == 0 ? Inventory::Worn::Left : Inventory::Worn::Right;
    const bool equipped = std::any_of(
      equipment.entries.begin(), equipment.entries.end(), [&](const auto& entry) {
        return entry.GetWorn() == worn && MatchesBoundWeapon(entry, now);
      });
    if (bound.worn && !equipped) {
      bound = {}; // Skyrim dispels the summon on unequip.
    } else {
      bound.worn = equipped;
    }
  }
}

bool MpActor::HasActiveBoundWeapon(
  uint32_t formId, std::chrono::system_clock::time_point now) const
{
  return std::any_of(pImpl->boundWeapons.begin(), pImpl->boundWeapons.end(),
                     [&](const auto& bound) {
    return bound.formId == formId && bound.worn && now < bound.until;
  });
}

void MpActor::GiveSpellPerk(uint32_t perkId,
                            std::chrono::system_clock::time_point until)
{
  if (!perkId) {
    return;
  }
  auto& perks = pImpl->spellPerks;
  const auto it = std::find_if(perks.begin(), perks.end(), [&](const auto& p) {
    return p.first == perkId;
  });
  if (it == perks.end()) {
    perks.push_back({ perkId, until });
  } else {
    it->second = until; // A second cast starts its time again.
  }
}

std::vector<uint32_t> MpActor::GetSpellPerks(
  std::chrono::system_clock::time_point now) const
{
  std::vector<uint32_t> held;
  for (const auto& [perkId, until] : pImpl->spellPerks) {
    if (now < until) {
      held.push_back(perkId);
    }
  }
  return held;
}

void MpActor::RecordSpellInFlight(
  uint32_t spellId, float durationMult,
  std::chrono::system_clock::time_point flightEnds,
  std::chrono::system_clock::time_point now)
{
  auto& casts = pImpl->spellsInFlight;
  std::erase_if(casts, [&](const auto& cast) {
    return cast.spellId == spellId && now >= cast.flightEnds;
  });
  casts.push_back({ spellId, durationMult, flightEnds, {} });
}

std::optional<uint64_t> MpActor::BeginSpellStream(
  size_t hand, uint32_t spellId, float durationMult,
  std::chrono::milliseconds flight)
{
  if (IsStreamingSpell(hand, spellId)) {
    pImpl->spellStreams.at(hand).durationMult = durationMult;
    return std::nullopt;
  }
  const uint64_t id = ++pImpl->lastSpellStreamId;
  pImpl->spellStreams.at(hand) = { spellId, durationMult, flight, {}, id };
  return id;
}

void MpActor::CountSpellStream(size_t hand, uint32_t staffId,
                               std::chrono::system_clock::time_point now)
{
  auto& stream = pImpl->spellStreams.at(hand);
  stream.staffId = staffId;
  stream.paidUntil = now;
}

uint32_t MpActor::GetSpellStreamStaff(size_t hand) const
{
  const auto& stream = pImpl->spellStreams.at(hand);
  return stream.landsUntil ? 0 : stream.staffId;
}

float MpActor::TakeSpellStreamSeconds(
  size_t hand, std::chrono::system_clock::time_point now)
{
  auto& stream = pImpl->spellStreams.at(hand);
  if (!GetSpellStreamStaff(hand) || now <= stream.paidUntil) {
    return 0.f;
  }
  const std::chrono::duration<float> held = now - stream.paidUntil;
  stream.paidUntil = now;
  return held.count();
}

bool MpActor::IsStreamingSpell(size_t hand, uint32_t spellId) const
{
  const auto& stream = pImpl->spellStreams.at(hand);
  return spellId != 0 && stream.spellId == spellId && !stream.landsUntil;
}

bool MpActor::IsSpellStreaming(size_t hand, uint64_t streamId) const
{
  const auto& stream = pImpl->spellStreams.at(hand);
  return streamId != 0 && stream.id == streamId && !stream.landsUntil;
}

SpellWards::State& MpActor::EditSpellWards()
{
  return pImpl->spellWards;
}

void MpActor::EndSpellStream(size_t hand,
                             std::chrono::system_clock::time_point now)
{
  WeaponCharge::SpendOnStream(*this, hand, now);
  auto& stream = pImpl->spellStreams.at(hand);
  if (!stream.landsUntil) {
    stream.landsUntil = now + stream.flight;
  }
}

bool MpActor::HasSpellLanding(uint32_t spellId, uint32_t targetId,
                              std::chrono::system_clock::time_point now) const
{
  for (const auto& stream : pImpl->spellStreams) {
    if (spellId && stream.spellId == spellId &&
        (!stream.landsUntil || now < *stream.landsUntil)) {
      return true;
    }
  }
  const auto& casts = pImpl->spellsInFlight;
  const auto newest = std::find_if(
    casts.rbegin(), casts.rend(),
    [&](const auto& cast) { return cast.spellId == spellId; });
  return std::any_of(casts.begin(), casts.end(), [&](const auto& cast) {
    return cast.spellId == spellId &&
      (now < cast.flightEnds || &cast == &*newest) &&
      std::find(cast.landedOn.begin(), cast.landedOn.end(), targetId) ==
      cast.landedOn.end();
  });
}

std::optional<float> MpActor::TakeSpellLanding(
  uint32_t spellId, uint32_t targetId,
  std::chrono::system_clock::time_point now)
{
  for (const auto& stream : pImpl->spellStreams) {
    if (spellId && stream.spellId == spellId &&
        (!stream.landsUntil || now < *stream.landsUntil)) {
      return stream.durationMult;
    }
  }
  auto& casts = pImpl->spellsInFlight;
  const auto newest = std::find_if(
    casts.rbegin(), casts.rend(),
    [&](const auto& cast) { return cast.spellId == spellId; });
  for (auto& cast : casts) {
    if (cast.spellId == spellId &&
        (now < cast.flightEnds || &cast == &*newest) &&
        std::find(cast.landedOn.begin(), cast.landedOn.end(), targetId) ==
          cast.landedOn.end()) {
      cast.landedOn.push_back(targetId);
      return cast.durationMult;
    }
  }
  return std::nullopt;
}

void MpActor::SetGhost(bool ghost)
{
  pImpl->ghost = ghost;
  if (ghost && pImpl->falls.CancelPending()) {
    ResyncFallHealth(pImpl->newestTeleportSeq);
  }
}

bool MpActor::IsGhost() const noexcept
{
  return pImpl->ghost;
}

void MpActor::SetEquipment(const Equipment& newEquipment)
{
  if (auto* world = GetParent()) {
    const auto left = pImpl->selfHealing[0].spell;
    const auto right = pImpl->selfHealing[1].spell;
    const auto robes = (left || right) && GetUserId() != Networking::InvalidUserId
      ? world->GetSpellcastingRobesFor(GetFormId())
      : SpellcastingRobes::RobesFor{};
    const bool lostRobe = robes &&
      !SpellcastingRobes::HasWornRobe(newEquipment, robes);
    if (left && (lostRobe || left != newEquipment.leftSpell.value_or(0))) {
      EndSelfHealing(0, left, world->GetTimerNow());
    }
    if (right && (lostRobe || right != newEquipment.rightSpell.value_or(0))) {
      EndSelfHealing(1, right, world->GetTimerNow());
    }
  }
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.equipment = newEquipment; });

  // Thornswood #10537. See HoldsScroll.
  if (GetParent() && GetParent()->HasEspm()) {
    const auto scrolls = GetEquippedScroll();
    const auto weapons = GetEquippedWeapon();
    const auto lights = GetEquippedLight();
    const auto shields = GetEquippedShield();
    for (size_t hand = 0; hand < pImpl->heldScrolls.size(); ++hand) {
      const auto spell =
        hand == 0 ? newEquipment.leftSpell : newEquipment.rightSpell;
      if (scrolls[hand]) {
        pImpl->heldScrolls[hand] = scrolls[hand]->baseId;
      } else if (weapons[hand] || lights[hand] || shields[hand] ||
                 spell.value_or(0)) {
        pImpl->heldScrolls[hand] = 0;
      }
    }
  }
}

void MpActor::SendSpellcastingRobes()
{
  if (GetUserId() == Networking::InvalidUserId) {
    return;
  }
  if (auto robes = GetParent()->GetSpellcastingRobesDump(GetFormId())) {
    SendToUser(CreatePropertyMessage_(this, "spellcastingRobes", *robes),
               true);
  }
}

namespace {
// How unlike the pack's stack is to the worn weapon in what the two may
// disagree on: wear renames the pack's piece, and charge runs out of it.
std::pair<bool, float> UnlikeWorn(const Inventory::Entry& pack,
                                  const Inventory::Entry& worn)
{
  return { pack.name != worn.name, pack.ChargeApart(worn) };
}

bool SameWeapon(const Inventory::Entry& pack, const Inventory::Entry& worn)
{
  return pack.count > 0 && pack.baseId == worn.baseId &&
    pack.enchantmentId == worn.enchantmentId &&
    pack.poisonId == worn.poisonId && pack.poisonCount == worn.poisonCount;
}
}

bool MpActor::EditHeldWeapon(
  size_t hand, const std::function<void(Inventory::Entry&)>& change)
{
  const auto worn = hand == 0 ? Inventory::Worn::Left : Inventory::Worn::Right;
  const auto held = hand < 2 ? GetEquippedWeapon()[hand] : std::nullopt;
  Equipment equipment = GetEquipment();
  const auto entry =
    std::find_if(equipment.inv.entries.begin(), equipment.inv.entries.end(),
                 [&](const Inventory::Entry& e) {
                   return held && e.GetWorn() == worn && e == *held;
                 });
  if (entry == equipment.inv.entries.end()) {
    return false;
  }
  Inventory pack = GetInventory();
  const Inventory::Entry* stack = nullptr;
  for (const auto& e : pack.entries) {
    if (SameWeapon(e, *entry) &&
        (!stack || UnlikeWorn(e, *entry) < UnlikeWorn(*stack, *entry))) {
      stack = &e;
    }
  }
  if (!stack) {
    return false;
  }
  Inventory::Entry one = *stack;
  one.count = 1;
  pack.RemoveItems({ one });
  change(one);
  pack.AddItems({ one });
  change(*entry);
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.inv = pack;
    changeForm.equipment = equipment;
  });
  return true;
}

void MpActor::SetHealthRespawnPercentage(float percentage)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.healthRespawnPercentage = percentage;
  });
}

void MpActor::SetMagickaRespawnPercentage(float percentage)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.magickaRespawnPercentage = percentage;
  });
}

void MpActor::SetStaminaRespawnPercentage(float percentage)
{
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.staminaRespawnPercentage = percentage;
  });
}

void MpActor::AddToFaction(Faction faction, bool lazyLoad)
{
  if (factionsLoaded == false && lazyLoad)
    LoadFactions();

  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    if (!changeForm.factions.has_value()) {
      changeForm.factions = std::vector<Faction>();
      changeForm.factions.value().push_back(faction);
    } else {
      for (const auto& fact : changeForm.factions.value()) {
        if (faction.formDesc == fact.formDesc) {
          return;
        }
      }
      changeForm.factions.value().push_back(faction);
    }
  });
}

bool MpActor::IsInFaction(FormDesc factionForm, bool lazyLoad)
{
  if (factionsLoaded == false && lazyLoad)
    LoadFactions();

  const auto& factions = GetChangeForm().factions;

  if (!factions.has_value()) {
    return false;
  }

  for (const auto& faction : factions.value()) {
    if (faction.formDesc == factionForm) {
      return true;
    }
  }
  return false;
}

std::vector<Faction> MpActor::GetFactions(int minFactionRank,
                                          int maxFactionRank, bool lazyLoad)
{
  if (factionsLoaded == false && lazyLoad)
    LoadFactions();

  std::vector<Faction> result = std::vector<Faction>();

  if (minFactionRank < -128 || minFactionRank > 127 || maxFactionRank < -128 ||
      maxFactionRank > 127 || minFactionRank > maxFactionRank) {
    spdlog::warn(
      "Actor.GetFactions - minRank > maxRank or out of range (-128/127)");
    return result;
  }

  const auto& factions = GetChangeForm().factions;

  if (!factions.has_value()) {
    return result;
  }

  for (const auto& faction : factions.value()) {
    if (faction.rank >= minFactionRank && faction.rank <= maxFactionRank) {
      result.push_back(faction);
    }
  }

  return result;
}

int32_t MpActor::GetFactionReaction(MpActor& other)
{
  constexpr int32_t kNeutral = 0, kEnemy = 1, kAlly = 2, kFriend = 3;
  const auto worldState = GetParent();
  if (!worldState) {
    return kNeutral;
  }
  // A rank below 0 is no membership.
  std::set<uint32_t> others;
  for (const auto& faction : other.GetFactions(0, 127)) {
    others.insert(faction.formDesc.ToFormId(worldState->espmFiles));
  }
  std::set<int32_t> found;
  for (const auto& faction : GetFactions(0, 127)) {
    for (const auto& [target, reaction] : worldState->GetFactionReactions(
           faction.formDesc.ToFormId(worldState->espmFiles))) {
      if (others.count(target)) {
        found.insert(reaction);
      }
    }
  }
  for (const int32_t reaction : { kAlly, kFriend, kEnemy }) {
    if (found.count(reaction)) {
      return reaction;
    }
  }
  return kNeutral;
}

void MpActor::RemoveFromFaction(FormDesc factionForm, bool lazyLoad)
{
  if (factionsLoaded == false && lazyLoad)
    LoadFactions();

  EditChangeForm([&](MpChangeFormREFR& changeForm) {
    if (!changeForm.factions.has_value()) {
      return;
    }

    auto& factions = changeForm.factions.value();
    factions.erase(std::remove_if(factions.begin(), factions.end(),
                                  [&](const Faction& faction) {
                                    return faction.formDesc == factionForm;
                                  }),
                   factions.end());
  });
}

void MpActor::VisitProperties(CreateActorMessage& message,
                              VisitPropertiesMode mode)
{
  BaseActorValues baseActorValues;
  WorldState* worldState = GetParent();
  // this "if" is needed for unit testing: tests can call VisitProperties
  // without espm attached, which will cause tests to fail
  if (worldState && worldState->HasEspm()) {
    baseActorValues = GetRecordValues();
  }

  baseActorValues.health = GetNpcHealthFrom(baseActorValues.health);
  MpChangeForm changeForm = GetChangeForm();

  MpObjectReference::VisitProperties(message, mode);

  if (mode == VisitPropertiesMode::All && IsRaceMenuOpen()) {
    message.props.isRaceMenuOpen = true;
  }

  // Thornswood #9919. For the one whose character it is (ModActorValue).
  if (mode == VisitPropertiesMode::All && !pImpl->scriptValueMods.empty()) {
    message.customPropsJsonDumps.push_back(
      { "valueMods", GetValueModsDump() });
  }

  // Thornswood #10534. For everybody who comes near it.
  if (IsFrozen()) {
    message.customPropsJsonDumps.push_back({ "isFrozen", "true" });
  }
  if (IsRooted()) {
    message.customPropsJsonDumps.push_back({ "isRooted", "true" });
  }
  if (IsInvisible()) {
    message.customPropsJsonDumps.push_back({ "isInvisible", "true" });
  }

  if (mode == VisitPropertiesMode::All || IsServerControlled()) {
    baseActorValues.VisitBaseActorValuesAndPercentages(baseActorValues,
                                                       changeForm, message);
  }

  message.props.learnedSpells = changeForm.learnedSpells.GetLearnedSpells();
  // THORNSWOOD PATCH (Thornswood #4579). What disenchanting taught, which the
  // client's fresh game knows nothing of. Left out when there is none.
  if (!changeForm.learnedEnchantments.empty()) {
    message.props.learnedEnchantments =
      std::vector<uint32_t>(changeForm.learnedEnchantments.begin(),
                            changeForm.learnedEnchantments.end());
  }

  if (!changeForm.templateChain.empty()) {
    std::vector<uint32_t> templateChain;
    templateChain.reserve(changeForm.templateChain.size());

    for (auto& element : changeForm.templateChain) {
      templateChain.push_back(element.ToFormId(GetParent()->espmFiles));
    }

    message.props.templateChain = std::move(templateChain);
  }
}

void MpActor::Disable()
{
  if (ChangeForm().isDisabled) {
    return;
  }

  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSprinting,
                           false);
  for (auto& sink : pImpl->disableEventSinks) {
    sink->BeforeDisable(*this);
  }

  MpObjectReference::Disable();
  RemoveAshPile(); // Thornswood #9919

  for (auto [snippetIdx, promise] : pImpl->snippetPromises) {
    spdlog::warn("Disabling actor {:x} with pending snippet promise",
                 GetFormId());
    try {
      promise.Resolve(VarValue::None());
    } catch (std::exception& e) {
      // Not sure if this is possible, but better safe than sorry
      spdlog::error("Exception while resolving pending snippet promise: {}",
                    e.what());
    }
  }

  pImpl->snippetPromises.clear();
}

void MpActor::SendServerStateToObservers(const IMessageBase& message,
                                        bool reliable) const
{
  std::set<Networking::UserId> recipients;
  VisitCurrentActorListeners([&](MpActor& listener) {
    const auto user = listener.GetUserId();
    if (user != Networking::InvalidUserId && recipients.insert(user).second) {
      listener.SendToUser(message, reliable);
    }
  });
}

void MpActor::SendToUser(const IMessageBase& message, bool reliable)
{
  if (callbacks->sendToUser) {
    callbacks->sendToUser(this, message, reliable);
  } else {
    throw std::runtime_error("sendToUser is nullptr");
  }
}

void MpActor::SendToUserDeferred(const IMessageBase& message, bool reliable,
                                 int deferredChannelId,
                                 bool overwritePreviousChannelMessages)
{
  if (callbacks->sendToUserDeferred) {
    callbacks->sendToUserDeferred(this, message, reliable, deferredChannelId,
                                  overwritePreviousChannelMessages);
  } else {
    throw std::runtime_error("sendToUserDeferred is nullptr");
  }
}

Networking::UserId MpActor::GetUserId() const
{
  if (callbacks->getUserId) {
    return callbacks->getUserId(const_cast<MpActor*>(this));
  } else {
    throw std::runtime_error("getUserId is nullptr");
  }
}

MpActor& MpActor::GetActorToSendTo()
{
  // Only send to hoster if actor is offline (no active user)
  // This fixes December 2023 Update "invisible chat" bug
  bool isOffline = GetUserId() == Networking::InvalidUserId;

  auto worldState = GetParent();

  if (isOffline && worldState) {
    auto hosterIterator = worldState->hosters.find(GetFormId());
    if (hosterIterator != worldState->hosters.end()) {
      auto& hosterForm =
        worldState->LookupFormByIdNoLoad(hosterIterator->second);
      if (hosterForm) {
        if (auto hosterActor = hosterForm->AsActor()) {
          // Send messages such as Teleport, ChangeValues to our host
          return *hosterActor;
        }
      }
    }
  }

  return *this;
}

bool MpActor::OnEquip(uint32_t baseId)
{
  const auto& espm = GetParent()->GetEspm();
  auto lookupRes = espm.GetBrowser().LookupById(baseId);

  if (!lookupRes.rec) {
    return OnEquipMade(baseId);
  }

  const auto recordType = lookupRes.rec->GetType();

  // THORNSWOOD (Thornswood #10529). Nobody drinks a poison: it goes on a
  // weapon, which their game says by itself (WeaponMagic::PutPoisonOn).
  if (const auto* bottle = espm::Convert<espm::ALCH>(lookupRes.rec);
      bottle && bottle->GetData(GetParent()->GetEspmCache()).isPoison) {
    return false;
  }

  const bool isSpell = recordType == "SPEL";
  const bool isBook = recordType == "BOOK";
  const bool isIngredient = recordType == "INGR";
  const bool isPotion = recordType == "ALCH";

  bool isTorch = false;
  if (espm::utils::Is<espm::LIGH>(recordType)) {
    auto& compressedFieldsCache = GetParent()->GetEspmCache();
    auto light = espm::Convert<espm::LIGH>(lookupRes.rec);
    auto res = light->GetData(compressedFieldsCache);
    isTorch = res.data.flags & espm::LIGH::Flags::CanBeCarried;
  }

  const bool isScroll = recordType == "SCRL";
  const bool isWeapon = recordType == "WEAP";
  const bool isArmor = recordType == "ARMO";
  const bool isAmmo = recordType == "AMMO";

  if (!(isSpell || isIngredient || isPotion || isBook || isTorch || isScroll ||
        isWeapon || isArmor || isAmmo)) {
    return false;
  }

  const bool hasItem = isSpell
    ? ChangeForm().learnedSpells.IsSpellLearned(baseId)
    : GetInventory().GetItemCount(baseId) > 0;

  if (!hasItem) {
    return false;
  }

  bool spellLearned = false;
  if (isIngredient || isPotion) {
    EatItem(baseId, recordType);

    std::vector<std::optional<
      std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
      spSnippetArgs;

    SpSnippetObjectArgument spSnippetObjectArgument;
    spSnippetObjectArgument.formId = baseId;
    spSnippetObjectArgument.type = isIngredient ? "Ingredient" : "Potion";

    spSnippetArgs.push_back(spSnippetObjectArgument);
    spSnippetArgs.push_back(false);
    spSnippetArgs.push_back(false);

    for (auto listener : GetActorListeners()) {
      if (listener != this) {
        SpSnippet("Actor", "EquipItem", spSnippetArgs, GetFormId())
          .Execute(listener, SpSnippetMode::kNoReturnResult);
      }
    }
  } else if (isBook) {
    spellLearned = ReadBook(baseId);
  }

  if (isIngredient || isPotion || spellLearned) {
    /*
      THORNSWOOD PATCH (Thornswood #3163). The client says what was eaten
      by its base id alone, and food carries its days left on its name
      ("Venison (6 days left)"), so the one eaten is taken from the plain
      stack first and then from a stack that differs only in its name
      (Inventory::ResolveRemoval). RemoveItem matched the plain entry
      exactly, so eating a named one threw here after its effects had
      landed and the server kept the food: a meal that cost nothing.
    */
    RemoveItems(GetInventory().ResolveRemoval({ Inventory::Entry(baseId, 1) }),
                nullptr);
  }

  const VarValue args[] = {
    VarValue(std::make_shared<EspmGameObject>(lookupRes)), VarValue::None()
  };

  SendPapyrusEvent("OnObjectEquipped", args, std::size(args));

  return true;
}

bool MpActor::OnEquipMade(uint32_t baseId)
{
  /*
    THORNSWOOD PATCH (Thornswood #1649). Drinking a bottle somebody brewed.

    Before, a brewed bottle was kept under the runtime id the brewing game
    gave it, and OnEquip found no record for that id and stopped: the bottle
    stayed in the server's pack however often it was drunk, onEatItem never
    fired, and nothing it did reached the server. Now the pack holds it by
    its contents, so the effects are right here.
  */
  const Inventory::Entry* held = nullptr;
  for (const auto& entry : GetInventory().entries) {
    if (entry.baseId == baseId && entry.made && entry.count > 0) {
      held = &entry;
      break;
    }
  }
  // Thornswood #10529. A poison goes on a blade, not down the throat, and
  // their game says so by itself (WeaponMagic::PutPoisonOn).
  if (!held || held->made->poison) {
    return false;
  }

  // One off the very stack it was drunk from, everything on it kept: a brew
  // whose onCraft named its output (Thornswood #3026) carries that name too,
  // and an entry of `made` alone would not match it.
  Inventory::Entry one = *held;
  one.count = 1;

  std::vector<espm::Effects::Effect> effects;
  for (const auto& e : one.made->effects) {
    espm::Effects::Effect effect;
    effect.effectId = e.effectId;
    effect.magnitude = e.magnitude;
    effect.areaOfEffect = e.area;
    effect.duration = e.duration;
    effects.push_back(effect);
  }
  EatItemEvent eatItemEvent(this, baseId, std::move(effects));
  eatItemEvent.Fire(GetParent());

  RemoveItems({ one });
  return true;
}

void MpActor::AddEventSink(std::shared_ptr<DestroyEventSink> sink)
{
  pImpl->destroyEventSinks.insert(sink);
}

void MpActor::RemoveEventSink(std::shared_ptr<DestroyEventSink> sink)
{
  pImpl->destroyEventSinks.erase(sink);
}

void MpActor::AddEventSink(std::shared_ptr<DisableEventSink> sink)
{
  pImpl->disableEventSinks.insert(sink);
}

void MpActor::RemoveEventSink(std::shared_ptr<DisableEventSink> sink)
{
  pImpl->disableEventSinks.erase(sink);
}

MpChangeForm MpActor::GetChangeForm() const
{
  auto res = MpObjectReference::GetChangeForm();
  res.recType = MpChangeForm::ACHR;
  return res;
}

void MpActor::ApplyChangeForm(const MpChangeForm& newChangeForm)
{
  if (newChangeForm.recType != MpChangeForm::ACHR) {
    throw std::runtime_error(
      "Expected record type to be ACHR, but found REFR");
  }
  ReleaseHostedActors();
  InvalidateRuntimeIdentity();
  // THORNSWOOD PATCH (Thornswood #8391). Values over time belong to the
  // state the new change form replaces; it carries none of its own.
  EndValuesOverTime(false);
  pImpl->rateSources.clear();
  // Thornswood #8416. So do the gamemode's additions: it writes them again
  // for the character it puts in the world.
  pImpl->gamemodeValueAdds.clear();
  // Thornswood #9823. And what its perks do to a hit, the same way.
  pImpl->gamemodeHitMods.clear();
  pImpl->lastBlockedHitAt.reset();
  pImpl->staminaAtSwing.reset();

  // Published-to-hidden only. An NPC stays published with an empty dump, so
  // an empty dump alone must not remove anyone. Do this before the assign,
  // while ShouldPublishToOtherClients() is still true.
  const bool wasPublished = ShouldPublishToOtherClients();
  if (newChangeForm.appearanceDump.empty() && wasPublished &&
      !ShouldPublishToOtherClients(false)) {
    UnsubscribeOtherListeners(*this);
  }

  MpObjectReference::ApplyChangeForm(newChangeForm);
  EditChangeForm(
    [&](MpChangeForm& changeForm) {
      changeForm = static_cast<const MpChangeForm&>(newChangeForm);

      // Actor without appearance would not be visible so we force player to
      // choose appearance
      if (changeForm.appearanceDump.empty()) {
        changeForm.isRaceMenuOpen = true;
      }

      // The base values (health, magicka, stamina and the rest) come from
      // the esp/esm files, so a saved form never keeps a stale base. The
      // percentages are the actor's own state and are kept as saved, for a
      // character as for an NPC: replacing them put every character back at
      // full health, magicka and stamina at each server start and each
      // restore (Thornswood #7034). A dead character is respawned by
      // PartOne::SetUserActor, which sets its respawn percentages.
      if (GetParent() && GetParent()->HasEspm()) {
        EnsureTemplateChainEvaluated(GetParent()->GetEspm(),
                                     Mode::NoRequestSave);
        const auto savedValues = changeForm.actorValues;
        changeForm.actorValues = GetRecordValues();
        changeForm.actorValues.healthPercentage = savedValues.healthPercentage;
        changeForm.actorValues.magickaPercentage = savedValues.magickaPercentage;
        changeForm.actorValues.staminaPercentage = savedValues.staminaPercentage;
      }
    },
    Mode::NoRequestSave);
  // THORNSWOOD (Thornswood #10192). What an NPC holds is worked out from its
  // pack, and Init did so before this form replaced the result. An archer
  // saved before NPCs wore their arrows so came back at every start with a
  // bow and no arrow on it, and never shot. A person's outfit is their own.
  if (!IsCreatedAsPlayer() && GetProfileId() < 0 && GetParent() &&
      GetParent()->HasEspm()) {
    EquipBestWeapon();
  }
  ReapplyMagicEffects();

  if (IsServerControlled()) {
    // A later saved form may replace a death deadline after a timer was queued.
    // Invalidate that callback and schedule from the restored persisted state.
    ++pImpl->respawnTimerIndex;
    pImpl->isRespawning = false;
  }

  // We do the same in PartOne::SetUserActor for player characters
  if (IsDead() && !IsRespawning()) {
    spdlog::info("MpActor::ApplyChangeForm {:x} - respawning dead actor",
                 GetFormId());
    RespawnWithDelay();
  }

  // Mirrors MpObjectReference impl
  // Perform all required grid operations
  newChangeForm.isDisabled ? Disable() : Enable();
  SetCellOrWorldObsolete(newChangeForm.worldOrCellDesc);
  SetPos(newChangeForm.position);

  // SetAppearance publishes on hidden-to-visible. A live save load that
  // writes a face must do the same, or the player stays invisible.
  if (!wasPublished && ShouldPublishToOtherClients()) {
    ForceSubscriptionsUpdate();
  }
}

uint32_t MpActor::NextSnippetIndex(
  std::optional<Viet::Promise<VarValue>> promise)
{
  auto res = pImpl->snippetIndex++;
  if (promise) {
    pImpl->snippetPromises[res] = *promise;
  }
  return res;
}

void MpActor::ResolveSnippet(uint32_t snippetIdx, VarValue v)
{
  auto it = pImpl->snippetPromises.find(snippetIdx);
  if (it != pImpl->snippetPromises.end()) {
    auto& promise = it->second;
    promise.Resolve(v);
    pImpl->snippetPromises.erase(it);
  }
}

bool MpActor::IsGodMode() const noexcept
{
  return pImpl->godModeRuntime != 0 &&
    pImpl->godModeRuntime == GetRuntimeIdentity();
}

void MpActor::SetGodMode(bool value)
{
  if (value && (IsDead() || pImpl->isRespawning || !GetRuntimeIdentity()))
    throw std::invalid_argument("Cannot protect a dead or unavailable actor");
  pImpl->godModeRuntime = value ? GetRuntimeIdentity() : 0;
  if (value && pImpl->falls.CancelPending()) {
    ResyncFallHealth(pImpl->newestTeleportSeq);
  }
}

void MpActor::ResyncFallHealth(uint32_t teleportSeq)
{
  if (teleportSeq != pImpl->newestTeleportSeq || !GetRuntimeIdentity() ||
      GetUserId() == Networking::InvalidUserId || IsDead() || IsRespawning() ||
      IsDisabled()) {
    return;
  }
  NetSendChangeValues(GetActorValues(),
                      std::vector<espm::ActorValue>{ espm::ActorValue::Health });
}

void MpActor::ConfirmOwnerHealth() noexcept
{
  pImpl->falls.OwnerHealth();
}

// Thornswood #8899. The two reports have their own owner and sequence.
// Never infer a fall from a change of health or a nearby animation.
void MpActor::ReportFall(uint32_t seq, uint32_t teleportSeq,
                         std::optional<FallReports::Landing> landing,
                         std::optional<float> health)
{
  if (teleportSeq != pImpl->newestTeleportSeq || !GetRuntimeIdentity() ||
      GetUserId() == Networking::InvalidUserId) {
    return;
  }
  const bool unavailable = IsDead() || IsRespawning() || IsDisabled();
  const bool protectedActor = IsGodMode() || IsGhost();
  const auto current = GetActorValues().healthPercentage;
  bool rejected = false;
  const auto fall = pImpl->falls.Take(seq, landing, health, current,
                                      unavailable || protectedActor, &rejected);
  if (!fall) {
    // As for a protected ChangeValues loss, tell the owner what was kept.
    if (rejected && !unavailable) ResyncFallHealth(teleportSeq);
    return;
  }

  // Take the measured drop without overwriting freshly restored health
  // with an older starting value.
  const auto healthAfter = fall->staleStart && ShouldSkipRestoration()
    ? std::max(fall->health, static_cast<float>(current - fall->loss))
    : fall->health;
  if (healthAfter >= current) {
    return;
  }

  // This is a finite decrease only. SetPercentage would replace a lethal
  // zero with the gamemode's downed floor, so report the accepted loss first.
  // A listener can remove the actor or start another life synchronously.
  const auto keepAlive = GetParent()->LookupFormById(GetFormId());
  const auto runtime = GetRuntimeIdentity();
  FallDamageEvent event(GetFormId(), fall->loss);
  event.Fire(GetParent());
  if (!HasRuntimeIdentity(runtime) || IsDead() || IsRespawning() ||
      GetActorValues().healthPercentage != current) {
    return;
  }
  SetPercentage(espm::ActorValue::Health, healthAfter);
  if (healthAfter == fall->health && healthAfter > 0 && HasRuntimeIdentity(runtime) &&
      !IsDead() && !IsRespawning() && !IsGhost() && !IsGodMode() &&
      teleportSeq == pImpl->newestTeleportSeq &&
      GetActorValues().healthPercentage == healthAfter) {
    pImpl->falls.AllowFollowUp(seq, *fall);
  }
  if ((healthAfter > fall->health || fall->pendingCorrection) && healthAfter > 0 &&
      HasRuntimeIdentity(runtime)) {
    ResyncFallHealth(teleportSeq);
  }
}

FallReports::FollowUp MpActor::TakeFallFollowUp(uint32_t seq) noexcept
{
  return pImpl->falls.TakeFollowUp(seq, ShouldSkipRestoration());
}

void MpActor::SetPercentage(espm::ActorValue av, float percentage)
{
  if (IsDead() || pImpl->isRespawning) {
    return;
  }
  // Thornswood #1626. The actor's own machine reported this zero, so a death
  // the gamemode refuses is answered with the health it kept.
  bool tellKeptHealth = false;
  if (av == espm::ActorValue::Health && (IsGodMode() || IsGhost()) &&
      percentage < ChangeForm().actorValues.healthPercentage) {
    percentage = ChangeForm().actorValues.healthPercentage;
    tellKeptHealth = true;
  }
  if (av == espm::ActorValue::Health && percentage <= 0.f) {
    const auto keepAlive = GetParent()->LookupFormById(GetFormId());
    const auto runtimeIdentity = GetRuntimeIdentity();
    const auto kept = AskBeforeDeath(nullptr);
    if (!HasRuntimeIdentity(runtimeIdentity) || IsDead() ||
        pImpl->isRespawning) {
      return;
    }
    if (!kept) {
      Kill(nullptr);
      return;
    }
    percentage = *kept;
    tellKeptHealth = true;
  }
  EditChangeForm([&](MpChangeForm& changeForm) {
    switch (av) {
      case espm::ActorValue::Health:
        ConfirmOwnerHealth();
        changeForm.actorValues.healthPercentage = percentage;
        break;
      case espm::ActorValue::Magicka:
        changeForm.actorValues.magickaPercentage = percentage;
        break;
      case espm::ActorValue::Stamina:
        changeForm.actorValues.staminaPercentage = percentage;
        break;
      default:
        break;
    }
  });

  // Updating timestamp. Note: calling this multiple times for different AVs
  // is fine but might be slightly inefficient if batched.
  SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());

  if (tellKeptHealth) {
    static const std::vector<espm::ActorValue> kHealthAvFilter = {
      espm::ActorValue::Health
    };
    NetSendChangeValues(ChangeForm().actorValues, kHealthAvFilter);
  }
}

void MpActor::SetPercentages(const ActorValues& requestedActorValues,
                             MpActor* aggressor)
{
  ApplyPercentages(requestedActorValues, aggressor, false);
}

void MpActor::ApplyPercentages(const ActorValues& requestedActorValues,
                               MpActor* aggressor, bool sentHealth)
{
  if (IsDead() || pImpl->isRespawning) {
    return;
  }
  ActorValues actorValues = requestedActorValues;
  if (IsGodMode() || IsGhost())
    actorValues.healthPercentage = std::max(
      actorValues.healthPercentage, ChangeForm().actorValues.healthPercentage);
  if (actorValues.healthPercentage <= 0.f) {
    Kill(aggressor);
    return;
  }
  const auto previous = ChangeForm().actorValues.healthPercentage;
  if (previous != actorValues.healthPercentage) {
    if (sentHealth && GetUserId() != Networking::InvalidUserId) {
      pImpl->falls.ServerHealth(previous, actorValues.healthPercentage);
    } else {
      ConfirmOwnerHealth();
    }
  }
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.actorValues.healthPercentage = actorValues.healthPercentage;
    changeForm.actorValues.magickaPercentage = actorValues.magickaPercentage;
    changeForm.actorValues.staminaPercentage = actorValues.staminaPercentage;
  });
  SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
}

void MpActor::NetSendChangeValues(
  const ActorValues& actorValues,
  const std::optional<std::vector<espm::ActorValue>>& avFilter)
{
  ChangeValuesMessage message;
  message.idx = GetIdx();

  static const std::vector<espm::ActorValue> kDefaultAvFilter = {
    espm::ActorValue::Health, espm::ActorValue::Magicka,
    espm::ActorValue::Stamina
  };

  const std::vector<espm::ActorValue>& avFilterRef =
    avFilter.has_value() ? *avFilter : kDefaultAvFilter;

  int numUpdatedValues = 0;

  if (avFilterRef.empty()) {
    // If no filter is provided, send all actor values
    message.data.health = actorValues.healthPercentage;
    message.data.magicka = actorValues.magickaPercentage;
    message.data.stamina = actorValues.staminaPercentage;
    numUpdatedValues = 3;
  } else {
    // Filter actor values based on the provided filter
    for (const auto& av : avFilterRef) {
      switch (av) {
        case espm::ActorValue::Health:
          message.data.health = actorValues.healthPercentage;
          numUpdatedValues++;
          break;
        case espm::ActorValue::Magicka:
          message.data.magicka = actorValues.magickaPercentage;
          numUpdatedValues++;
          break;
        case espm::ActorValue::Stamina:
          message.data.stamina = actorValues.staminaPercentage;
          numUpdatedValues++;
          break;
        default:
          break;
      }
    }
  }

  if (numUpdatedValues > 0) {
    if (IsServerControlled()) {
      SendServerStateToObservers(message, true);
    } else {
      GetActorToSendTo().SendToUser(message, true);
    }
  }
}

void MpActor::NetSetPercentages(
  const ActorValues& requestedActorValues, MpActor* aggressor,
  const std::optional<std::vector<espm::ActorValue>>& avFilter)
{
  const auto keepAlive = GetParent()->LookupFormById(GetFormId());
  if (keepAlive.get() != this) return;
  const auto runtimeIdentity = GetRuntimeIdentity();
  const auto keepAggressor = aggressor
    ? aggressor->GetParent()->LookupFormById(aggressor->GetFormId()) : nullptr;
  if (aggressor && keepAggressor.get() != aggressor) return;
  const auto aggressorRuntime = aggressor ? aggressor->GetRuntimeIdentity() : 0;
  ActorValues actorValues = requestedActorValues;
  if (IsGodMode() || IsGhost())
    actorValues.healthPercentage = std::max(
      actorValues.healthPercentage, ChangeForm().actorValues.healthPercentage);
  // Thornswood #1626. A write that would kill asks the gamemode first, before
  // the zero goes to any machine. A refusal sends the health it kept instead.
  if (actorValues.healthPercentage <= 0.f && !IsDead() &&
      !pImpl->isRespawning) {
    const auto kept = AskBeforeDeath(aggressor);
    if (!HasRuntimeIdentity(runtimeIdentity) ||
        (aggressor && !aggressor->HasRuntimeIdentity(aggressorRuntime)))
      return;
    if (kept)
      actorValues.healthPercentage = *kept;
    else if (aggressor)
      SendPendingKillMove(*aggressor);
  }
  NetSendChangeValues(actorValues, avFilter);
  if (!HasRuntimeIdentity(runtimeIdentity) ||
      (aggressor && !aggressor->HasRuntimeIdentity(aggressorRuntime))) return;
  const bool sentHealth = requestedActorValues.healthPercentage > 0.f &&
    (!avFilter || avFilter->empty() ||
     std::find(avFilter->begin(), avFilter->end(), espm::ActorValue::Health) !=
       avFilter->end());
  ApplyPercentages(actorValues, aggressor, sentHealth);
}

std::chrono::steady_clock::time_point
MpActor::GetLastAttributesPercentagesUpdate()
{
  return pImpl->lastAttributesUpdateTimePoint;
}

std::chrono::steady_clock::time_point MpActor::GetLastHitTime(
  std::optional<uint32_t> targetId, std::optional<size_t> hand) const
{
  const auto& hits = pImpl->lastHitTimesLRU;
  for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
    if ((!targetId || it->targetId == *targetId) &&
        (!hand || it->hand == *hand)) {
      return it->at;
    }
  }
  return std::chrono::steady_clock::time_point();
}

void MpActor::SetLastAttributesPercentagesUpdate(
  std::chrono::steady_clock::time_point timePoint)
{
  pImpl->lastAttributesUpdateTimePoint = timePoint;
}

void MpActor::SetLastHitTime(uint32_t targetId,
                             std::chrono::steady_clock::time_point timePoint,
                             size_t hand)
{
  constexpr size_t kMaxHitMemory = 16;

  auto& hits = pImpl->lastHitTimesLRU;

  auto it = std::find_if(hits.begin(), hits.end(), [&](const auto& entry) {
    return entry.targetId == targetId && entry.hand == hand;
  });

  if (it != hits.end()) {
    it->at = timePoint;
    std::rotate(it, it + 1, hits.end());
    return;
  }

  if (kMaxHitMemory > 0) {
    if (hits.size() >= kMaxHitMemory) {
      hits.erase(hits.begin());
    }
    hits.push_back({ targetId, hand, timePoint });
  }
}

size_t MpActor::CountRecentHits(std::chrono::duration<float> timeWindow,
                                std::optional<size_t> hand) const
{
  size_t count = 0;
  const auto now = std::chrono::steady_clock::now();
  for (const auto& entry : pImpl->lastHitTimesLRU) {
    if ((!hand || entry.hand == *hand) && now - entry.at < timeWindow) {
      count++;
    }
  }
  return count;
}

std::chrono::duration<float> MpActor::GetDurationOfAttributesPercentagesUpdate(
  std::chrono::steady_clock::time_point now)
{
  std::chrono::duration<float> timeAfterRegeneration =
    now - pImpl->lastAttributesUpdateTimePoint;
  return timeAfterRegeneration;
}

const bool& MpActor::IsRaceMenuOpen() const
{
  return ChangeForm().isRaceMenuOpen;
}

const bool& MpActor::IsDead() const
{
  return ChangeForm().isDead;
}

const bool& MpActor::IsRespawning() const
{
  return pImpl->isRespawning;
}

bool MpActor::IsSpellLearned(const uint32_t spellId) const
{
  if (HasAuthoritativeSpellList() &&
      SpellTypeOf(GetParent(), spellId) == espm::SPEL::SpellType::Spell)
    return ChangeForm().learnedSpells.IsSpellLearned(spellId);
  return ChangeForm().learnedSpells.IsSpellLearned(spellId) ||
    IsSpellLearnedFromBase(spellId);
}

bool MpActor::IsSpellLearnedFromBase(const uint32_t spellId) const
{
  // TODO: support npc templates here?

  const auto npcData = espm::GetData<espm::NPC_>(GetBaseId(), GetParent());
  const auto npc = GetParent()->GetEspm().GetBrowser().LookupById(GetBaseId());

  // THORNSWOOD (#6716). The race is the actor's own (GetRaceId: the
  // appearance's race, else the base record's through its templates), not
  // the base record's. Every person is created on the Player record, whose
  // race is Nord, so every person held the Nord power (Battle Cry) and no
  // person of another race held their own (a Dunmer's Ancestor's Wrath was
  // refused at the cast as not held).
  const uint32_t raceId = GetRaceId();

  const auto raceData = espm::GetData<espm::RACE>(raceId, GetParent());
  const auto race = GetParent()->GetEspm().GetBrowser().LookupById(raceId);

  for (auto npcSpellRaw : npcData.spells) {
    const auto npcSpell = npc.ToGlobalId(npcSpellRaw);
    if (npcSpell != spellId) {
      continue;
    }
    // THORNSWOOD (#1688). A person is created on the Player record, and the
    // Player record's spell list is what a new game starts the player with:
    // Flames and Healing, plus the PCHealRateCombat ability. A person holds
    // the ability and none of the spells; those come from the server.
    if (InheritsBaseSpell(GetBaseId(), SpellTypeOf(GetParent(), npcSpell))) {
      return true;
    }
    break;
  }

  for (auto raceSpellRaw : raceData.spells) {
    const auto raceSpell = race.ToGlobalId(raceSpellRaw);
    if (raceSpell == spellId) {
      return true;
    }
  }

  return false;
}

bool MpActor::InheritsBaseSpell(uint32_t baseId,
                                espm::SPEL::SpellType spellType)
{
  constexpr uint32_t kPlayerRecordId = 0x7;
  if (baseId != kPlayerRecordId) {
    return true;
  }
  return spellType == espm::SPEL::SpellType::Ability;
}

bool MpActor::HasSkillUnlock(const char* name) const
{
  if (!IsCreatedAsPlayer()) return true;
  const auto state = nlohmann::json::parse(
    GetDynamicFields().GetValueDump("thornswoodCharacter"), nullptr, false);
  if (!state.is_object()) return true;
  const auto unlocks = state.find("unlocks");
  // Older gamemode builds did not publish the policy. New gamemode writes an
  // explicit object even if empty to turn on the skill gates for this actor.
  if (unlocks == state.end()) return true;
  if (!unlocks->is_object()) return false;
  const auto skill = unlocks->find(name);
  return skill != unlocks->end() && skill->is_number_unsigned() &&
    skill->get<unsigned>() > 0;
}

bool MpActor::MayPickpocket(const MpActor& thief, const MpActor& mark)
{
  if (&thief == &mark || !thief.IsCreatedAsPlayer() ||
      !mark.IsCreatedAsPlayer()) {
    return false;
  }
  if (thief.IsDead() || mark.IsDead() || thief.IsDisabled() ||
      mark.IsDisabled()) {
    return false;
  }
  if (!thief.HasSkillUnlock("rob") || !thief.GetAnimationVariableBool("IsSneaking")) {
    return false;
  }
  if (thief.GetCellOrWorld() != mark.GetCellOrWorld()) {
    return false;
  }
  return (thief.GetPos() - mark.GetPos()).SqrLength() <=
    kPickpocketReach * kPickpocketReach;
}

bool MpActor::IsHeldDown() const
{
  const auto record = nlohmann::json::parse(
    GetDynamicFields().GetValueDump("thornswoodDown"), nullptr, false);
  if (!record.is_object()) return false;
  const auto down = record.find("down");
  return down != record.end() && down->is_boolean() && down->get<bool>();
}

bool MpActor::MaySearchDowned(const MpActor& taker, const MpActor& mark)
{
  if (&taker == &mark || !taker.IsCreatedAsPlayer() ||
      !mark.IsCreatedAsPlayer()) {
    return false;
  }
  if (taker.IsDead() || mark.IsDead() || taker.IsDisabled() ||
      mark.IsDisabled()) {
    return false;
  }
  if (!mark.IsHeldDown()) {
    return false;
  }
  if (taker.GetCellOrWorld() != mark.GetCellOrWorld()) {
    return false;
  }
  return (taker.GetPos() - mark.GetPos()).SqrLength() <=
    kPickpocketReach * kPickpocketReach;
}

bool MpActor::MayOpenPack(const MpActor& taker, const MpActor& mark)
{
  return MayPickpocket(taker, mark) || MaySearchDowned(taker, mark);
}

bool MpActor::MayTakeWorn(const MpActor& thief, const MpActor& mark,
                          uint32_t baseId, uint32_t count)
{
  if (count != 1 || !MayPickpocket(thief, mark) ||
      HitMods::Of(thief, HitMods::kPickpocketWornJewellery, 0.f) <= 0.f) {
    return false;
  }
  auto* worldState = mark.GetParent();
  if (!worldState->HasKeyword(baseId, "VendorItemJewelry") ||
      worldState->HasKeyword(baseId, "ClothingCirclet")) {
    return false;
  }
  return mark.GetInventory().GetItemCount(baseId) >= count;
}

uint64_t MpActor::GetUnwornCount(uint32_t baseId) const
{
  const uint64_t carried = GetInventory().GetItemCount(baseId);
  uint64_t worn = 0;
  for (const auto& entry : GetEquipment().inv.entries) {
    if (entry.baseId == baseId && entry.GetWorn() != Inventory::Worn::None) {
      worn += entry.count;
    }
  }
  return worn >= carried ? 0 : carried - worn;
}

std::vector<uint32_t> MpActor::GetSpellList() const
{
  return ChangeForm().learnedSpells.GetLearnedSpells();
}

std::unique_ptr<const Appearance> MpActor::GetAppearance() const
{
  auto& changeForm = ChangeForm();
  if (changeForm.appearanceDump.size() > 0) {
    simdjson::dom::parser p;
    auto doc = p.parse(changeForm.appearanceDump).value();

    std::unique_ptr<const Appearance> res;
    res.reset(new Appearance(Appearance::FromJson(doc)));
    return res;
  }
  return nullptr;
}

const std::string& MpActor::GetAppearanceAsJson()
{
  return ChangeForm().appearanceDump;
}

bool MpActor::HasStoredAppearance() const
{
  return !ChangeForm().appearanceDump.empty();
}

bool MpActor::ShouldPublishToOtherClients(bool hasAppearance) const
{
  if (!IsCreatedAsPlayer() || hasAppearance) {
    return true;
  }

  // Profile-backed characters stay off other clients until a face is stored,
  // including the window between createActor and setUserActor.
  if (GetProfileId() >= 0) {
    return false;
  }

  if (callbacks && callbacks->getUserId &&
      GetUserId() != Networking::InvalidUserId) {
    return false;
  }

  return true;
}

bool MpActor::ShouldPublishToOtherClients() const
{
  return ShouldPublishToOtherClients(HasStoredAppearance());
}

namespace {
bool IsValidAnimEventName(const std::string& eventName)
{
  return std::all_of(eventName.begin(), eventName.end(),
                     [](char c) { return std::isalnum(c) || (c == '_'); });
}
}

std::string MpActor::GetLastAnimEventAsJson() const
{
  std::optional<AnimationData> anim = GetLastAnimEvent();

  if (!anim) {
    return "";
  }

  // Don't want bad anims to break JSON syntax
  if (!IsValidAnimEventName(anim->animEventName)) {
    return "";
  }

  std::string res = R"({"animEventName":)";
  res += '"' + anim->animEventName + '"';
  res += R"(,"numChanges":)";
  res += std::to_string(anim->numChanges);
  res += "}";
  return res;
}

const Equipment& MpActor::GetEquipment() const
{
  return ChangeForm().equipment;
}

uint32_t MpActor::GetRaceId() const
{
  const auto appearance = GetAppearance();
  auto* world = GetParent();

  if (appearance && (!world || !world->HasEspm() ||
                     world->IsLoadedRace(appearance->raceId))) {
    return appearance->raceId;
  }

  // Use the same template race as an actor without an appearance if an older
  // runtime admitted a missing race. Preserve the stored appearance itself.
  return EvaluateTemplate<espm::NPC_::UseTraits>(
    world, GetBaseId(), GetTemplateChain(),
    [](const auto& npcLookupResult, const auto& npcData) {
      return npcLookupResult.ToGlobalId(npcData.race);
    });
}

bool MpActor::IsWeaponDrawn() const
{
  return GetAnimationVariableBool("_skymp_isWeapDrawn");
}

espm::ObjectBounds MpActor::GetBounds() const
{
  return espm::GetData<espm::NPC_>(GetBaseId(), GetParent()).objectBounds;
}

const std::vector<FormDesc>& MpActor::GetTemplateChain() const
{
  return ChangeForm().templateChain;
}

void MpActor::SetTemplateChain(const std::vector<FormDesc>& templateChain)
{
  if (GetParent()) {
    throw std::runtime_error(
      "SetTemplateChain requires an actor no world has yet");
  }
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.templateChain = templateChain;
  });
}

void MpActor::CopyPerson(const MpActor& person)
{
  if (GetParent()) {
    throw std::runtime_error("CopyPerson requires an actor no world has yet");
  }
  // What is worn, and nothing else they carry. Each is the copy's own and no
  // item of the person's: it can't be taken, and is no quest's reference.
  Equipment worn;
  for (auto entry : person.GetEquipment().inv.entries) {
    if (!entry.count || entry.GetWorn() == Inventory::Worn::None) {
      continue;
    }
    entry.npcEquipment = true;
    entry.reference.reset();
    worn.inv.entries.push_back(std::move(entry));
  }
  Inventory pack = worn.inv;
  for (auto& entry : pack.entries) {
    entry.worn_.reset();
    entry.wornLeft.reset();
  }
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.appearanceDump = person.ChangeForm().appearanceDump;
    changeForm.equipment = worn;
    changeForm.inv = pack;
    changeForm.baseContainerAdded = true;
    changeForm.dynamicFields.SetValueDump(kCopiedPersonProperty,
                                          std::to_string(person.GetFormId()));
  });
}

uint32_t MpActor::GetCopiedPerson() const
{
  const auto& dump = GetDynamicFields().GetValueDump(kCopiedPersonProperty);
  if (dump == "null") {
    return 0;
  }
  const auto id = nlohmann::json::parse(dump, nullptr, false);
  return id.is_number_unsigned() ? id.get<uint32_t>() : 0;
}

BaseActorValues MpActor::GetRecordValues() const
{
  // Thornswood #9920: a copy of a person has the values everybody's base
  // gives its race, and not those of the record it stands on.
  constexpr uint32_t kPersonBase = 0x7;
  static const std::vector<FormDesc> kNoTemplates;
  const bool copy = GetCopiedPerson() != 0;
  return GetBaseActorValues(GetParent(), copy ? kPersonBase : GetBaseId(),
                            GetRaceId(),
                            copy ? kNoTemplates : ChangeForm().templateChain);
}

bool MpActor::IsCreatedAsPlayer() const
{
  return GetFormId() >= 0xff000000 && GetBaseId() <= 0x7;
}

const ActorValues& MpActor::GetActorValues() const
{
  return ChangeForm().actorValues;
}

const ActiveMagicEffectsMap& MpActor::GetActiveMagicEffects() const
{
  return ChangeForm().activeMagicEffects;
}

int32_t MpActor::GetProfileId() const
{
  return ChangeForm().profileId;
}

float MpActor::GetHealthRespawnPercentage() const
{
  return ChangeForm().healthRespawnPercentage;
}

float MpActor::GetMagickaRespawnPercentage() const
{
  return ChangeForm().magickaRespawnPercentage;
}

float MpActor::GetStaminaRespawnPercentage() const
{
  return ChangeForm().staminaRespawnPercentage;
}

bool MpActor::SendAndSetDeathState(bool isDead, bool shouldTeleport)
{
  spdlog::trace(
    "MpActor::SendAndSetDeathState {:x} - isDead: {}, shouldTeleport: {}",
    GetFormId(), isDead, shouldTeleport);

  auto position = GetSpawnPoint();

  std::optional<int64_t> nextGeneration;
  if (isDead || IsDead()) {
    pImpl->serverStaggerUntil = {};
    LowerServerShield();
    EndServerCast();
  }
  // Thornswood #10534. Told before the death, so a game that let a frozen
  // person go again does it before it lets them fall.
  if (isDead) {
    for (size_t kind = 0; kind < SpellHolds::kKinds; ++kind) {
      EndSpellHold(static_cast<SpellHolds::Kind>(kind));
    }
  }
  if (!isDead && IsDead() && IsServerControlled()) {
    const auto saved = nlohmann::json::parse(
      ChangeForm().dynamicFields.GetValueDump("_skympNpcLifeGeneration"));
    if (!saved.is_null() && (!saved.is_number_integer() || saved < 0 ||
                            saved >= 9007199254740991LL))
      throw std::runtime_error("Invalid persisted NPC life generation");
    nextGeneration = saved.is_null() ? 1 : saved.get<int64_t>() + 1;
  }

  // THORNSWOOD PATCH (Thornswood #8391). Death ends the values over time it
  // dispels, as the game's does, before anything else of the death runs.
  if (isDead && !IsDead())
    EndValuesOverTime(true);
  if (isDead != IsDead()) InvalidateRuntimeIdentity(isDead);
  const auto runtimeIdentity = GetRuntimeIdentity();
  auto respawnMsg = GetDeathStateMsg(position, isDead, shouldTeleport);
  if (IsServerControlled()) {
    if (respawnMsg.tChangeValues) {
      respawnMsg.tChangeValues->data.health = GetHealthRespawnPercentage();
    }
    SendServerStateToObservers(respawnMsg, true);
  } else {
    if (respawnMsg.tTeleport) {
      respawnMsg.tTeleport->teleportSeq = NumberTeleportForOwnClient();
    }
    GetActorToSendTo().SendToUser(respawnMsg, true);
  }
  if (!HasRuntimeIdentity(runtimeIdentity)) return false;

  EditChangeForm([&](MpChangeForm& changeForm) {
    if (nextGeneration) {
      changeForm.dynamicFields.SetValueDump("_skympNpcLifeGeneration",
                                            std::to_string(*nextGeneration));
    }
    changeForm.isDead = isDead;
    if (!isDead && IsServerControlled())
      changeForm.dynamicFields.SetValueDump("_skympServerRespawnAt", "0");
    changeForm.actorValues.healthPercentage =
      isDead ? 0.f : GetHealthRespawnPercentage();
    changeForm.actorValues.magickaPercentage =
      isDead ? 0.f : GetMagickaRespawnPercentage();
    changeForm.actorValues.staminaPercentage =
      isDead ? 0.f : GetStaminaRespawnPercentage();
  });

  if (!isDead) {
    // Thornswood #9919. Whole again, with a soul of its own.
    pImpl->soulTaken = false;
    SetCriticalStage(0);
    RemoveAshPile();
    if (!HasRuntimeIdentity(runtimeIdentity)) return false;
  }

  if (shouldTeleport) {
    SetCellOrWorldObsolete(position.cellOrWorldDesc);
    if (!HasRuntimeIdentity(runtimeIdentity)) return false;
    SetPos(position.pos);
    if (!HasRuntimeIdentity(runtimeIdentity)) return false;
    SetAngle(position.rot);
    if (!HasRuntimeIdentity(runtimeIdentity)) return false;
  }
  pImpl->serverCombatTarget = 0;
  pImpl->serverMovementSpeed = 0;
  if (IsServerControlled()) {
    SendServerStateToObservers(GetServerMovementMessage(), true);
  }
  return HasRuntimeIdentity(runtimeIdentity);
}

DeathStateContainerMessage MpActor::GetDeathStateMsg(
  const LocationalData& position, bool isDead, bool shouldTeleport)
{
  DeathStateContainerMessage res;
  res.tIsDead =
    PreparePropertyMessage_(this, "isDead", isDead ? "true" : "false");

  if (shouldTeleport) {
    res.tTeleport = TeleportMessage();
    res.tTeleport->idx = GetIdx();
    std::copy(&position.pos[0], &position.pos[0] + 3,
              std::begin(res.tTeleport->pos));
    std::copy(&position.rot[0], &position.rot[0] + 3,
              std::begin(res.tTeleport->rot));
    res.tTeleport->worldOrCell =
      position.cellOrWorldDesc.ToFormId(GetParent()->espmFiles);
  }

  if (!isDead) {
    constexpr float kAttributePercentageFull = 1.f;
    res.tChangeValues = ChangeValuesMessage();
    res.tChangeValues->idx = GetIdx();
    res.tChangeValues->data.health = kAttributePercentageFull;
    res.tChangeValues->data.magicka = kAttributePercentageFull;
    res.tChangeValues->data.stamina = kAttributePercentageFull;
  }

  return res;
}

void MpActor::EatItem(uint32_t baseId, espm::Type t)
{
  bool isIngredient = t == "INGR";
  bool isAlchemyItem = t == "ALCH";

  EatItemEvent eatItemEvent(this, baseId, isIngredient, isAlchemyItem);
  eatItemEvent.Fire(GetParent());
}

bool MpActor::ReadBook(const uint32_t baseId)
{
  ReadBookEvent readBookEvent(this, baseId);
  readBookEvent.Fire(GetParent());
  return readBookEvent.SpellLearned();
}

void MpActor::EnsureTemplateChainEvaluated(espm::Loader& loader,
                                           ChangeFormGuard::Mode mode)
{
  constexpr auto kPcLevel = 0;

  auto worldState = GetParent();
  if (!worldState) {
    return;
  }

  auto baseId = GetBaseId();
  if (baseId == 0x7 || baseId == 0) {
    return;
  }

  const auto& templateChain = ChangeForm().templateChain;

  // THORNSWOOD (Thornswood #9465). A saved chain is kept only while it is
  // one this base makes. Before, a chain was kept whenever each template
  // flag could still be read through it, which a chain of another NPC
  // always can: Thornswood-Last.esp changed the base of 3,445 leveled spots
  // and every one the server had saved kept its old chain, so its stats,
  // factions and AI stayed those of the NPC it was before.
  bool savedChainHolds = false;
  if (!templateChain.empty()) {
    std::vector<uint32_t> ids;
    try {
      for (const auto& desc : templateChain) {
        ids.push_back(desc.ToFormId(worldState->espmFiles));
      }
      savedChainHolds = LeveledListUtils::TemplateChainHolds(
        loader.GetBrowser(), baseId, ids, &worldState->scriptAddedForms);
    } catch (const std::exception&) {
      savedChainHolds = false;
    }
    if (!savedChainHolds) {
      spdlog::info("MpActor::EnsureTemplateChainEvaluated {:x} - the saved "
                   "template chain is not one its base {:x} makes, so it is "
                   "evaluated again with the factions it gave",
                   GetFormId(), baseId);
    }
  }

  if (savedChainHolds) {

    std::string errorTraits;
    std::string errorStats;
    std::string errorFactions;
    std::string errorSpelllist;
    std::string errorAIData;
    std::string errorAIPackages;
    std::string errorUnused;
    std::string errorBaseData;
    std::string errorInventory;
    std::string errorScript;
    std::string errorDefPackList;
    std::string errorAttackData;
    std::string errorKeywords;

    auto doNothing = [](const auto&, const auto&) { return 1; };

    EvaluateTemplateNoThrow<espm::NPC_::UseTraits>(
      worldState, baseId, templateChain, doNothing, &errorTraits);

    EvaluateTemplateNoThrow<espm::NPC_::UseStats>(
      worldState, baseId, templateChain, doNothing, &errorStats);

    EvaluateTemplateNoThrow<espm::NPC_::UseFactions>(
      worldState, baseId, templateChain, doNothing, &errorFactions);

    EvaluateTemplateNoThrow<espm::NPC_::UseSpelllist>(
      worldState, baseId, templateChain, doNothing, &errorSpelllist);

    EvaluateTemplateNoThrow<espm::NPC_::UseAIData>(
      worldState, baseId, templateChain, doNothing, &errorAIData);

    EvaluateTemplateNoThrow<espm::NPC_::UseAIPackages>(
      worldState, baseId, templateChain, doNothing, &errorAIPackages);

    EvaluateTemplateNoThrow<espm::NPC_::Unused>(
      worldState, baseId, templateChain, doNothing, &errorUnused);

    EvaluateTemplateNoThrow<espm::NPC_::UseBaseData>(
      worldState, baseId, templateChain, doNothing, &errorBaseData);

    EvaluateTemplateNoThrow<espm::NPC_::UseInventory>(
      worldState, baseId, templateChain, doNothing, &errorInventory);

    EvaluateTemplateNoThrow<espm::NPC_::UseScript>(
      worldState, baseId, templateChain, doNothing, &errorScript);

    EvaluateTemplateNoThrow<espm::NPC_::UseDefPackList>(
      worldState, baseId, templateChain, doNothing, &errorDefPackList);

    EvaluateTemplateNoThrow<espm::NPC_::UseAttackData>(
      worldState, baseId, templateChain, doNothing, &errorAttackData);

    EvaluateTemplateNoThrow<espm::NPC_::UseKeywords>(
      worldState, baseId, templateChain, doNothing, &errorKeywords);

    if (errorTraits.empty() && errorStats.empty() && errorFactions.empty() &&
        errorSpelllist.empty() && errorAIData.empty() &&
        errorAIPackages.empty() && errorUnused.empty() &&
        errorBaseData.empty() && errorInventory.empty() &&
        errorScript.empty() && errorDefPackList.empty() &&
        errorAttackData.empty() && errorKeywords.empty()) {
      return;
    }

    spdlog::info(
      "MpActor::EnsureTemplateChainEvaluate {:x} - One of EvaluateTemplate "
      "errored, forgetting previous template chain. Likely, an update on "
      "esp/esm side.",
      GetFormId());
  }

  const bool hadChain = !templateChain.empty();
  EditChangeForm(
    [&](MpChangeFormREFR& changeForm) {
      auto headNpc = loader.GetBrowser().LookupById(baseId);
      std::vector<uint32_t> res = LeveledListUtils::EvaluateTemplateChain(
        loader.GetBrowser(), headNpc, kPcLevel, &worldState->scriptAddedForms);
      std::vector<FormDesc> templateChain(res.size());
      std::transform(
        res.begin(), res.end(), templateChain.begin(), [&](uint32_t formId) {
          return FormDesc::FromFormId(formId, worldState->espmFiles);
        });
      changeForm.templateChain = std::move(templateChain);
      // THORNSWOOD (Thornswood #9465). The factions an NPC saved were read
      // through the chain it had (LoadFactions), so they go with it and are
      // read again through the new one.
      if (hadChain) {
        changeForm.factions.reset();
      }
    },
    mode);
  if (hadChain) {
    factionsLoaded = false;
  }
}

void MpActor::AddDeathItem(uint64_t expectedRuntimeIdentity)
{
  auto map = EvaluateDeathItem();
  for (auto& p : map) {
    if (!HasRuntimeIdentity(expectedRuntimeIdentity)) return;
    AddItem(p.first, p.second);
  }
}

void MpActor::LoadFactions()
{
  if (GetChangeForm().factions.has_value()) {
    factionsLoaded = true;
    return;
  }
  std::vector<Faction> factions = EvaluateTemplate<espm::NPC_::UseFactions>(
    GetParent(), GetBaseId(), GetTemplateChain(),
    [&](const auto& npcLookupResult, const auto& npcData) {
      std::vector<Faction> factions = std::vector<Faction>();
      for (auto npcFaction : npcData.factions) {
        Faction faction = Faction();
        faction.formDesc =
          FormDesc::FromFormId(npcLookupResult.ToGlobalId(npcFaction.formId),
                               GetParent()->espmFiles);
        faction.rank = npcFaction.rank;
        factions.push_back(faction);
      }
      return factions;
    });
  for (Faction faction : factions) {
    AddToFaction(faction, false);
  }
  factionsLoaded = true;
}

std::map<uint32_t, uint32_t> MpActor::EvaluateDeathItem()
{
  // Thornswood assigns body piles and Hunter yields. Never roll the plugin's
  // death list, including when deciding whether a respawn resets inventory.
  if (!IsCreatedAsPlayer() && GetProfileId() < 0) return {};
  auto worldState = GetParent();
  if (!worldState) {
    return {};
  }

  auto& loader = worldState->GetEspm();

  auto base = loader.GetBrowser().LookupById(GetBaseId());
  if (!base.rec) {
    spdlog::error("EvaluateDeathItem {:x} - No base form", GetFormId());
    return {};
  }

  auto npc = espm::Convert<espm::NPC_>(base.rec);
  if (!npc) {
    spdlog::error(
      "EvaluateDeathItem {:x} - Expected base type to be NPC_, but got {}",
      GetFormId(), base.rec->GetType().ToString());
    return {};
  }

  uint32_t baseId = base.ToGlobalId(base.rec->GetId());
  auto& templateChain = ChangeForm().templateChain;

  uint32_t deathItemId = EvaluateTemplate<espm::NPC_::UseTraits>(
    worldState, baseId, templateChain,
    [](const auto& npcLookupResult, const auto& npcData) {
      return npcLookupResult.ToGlobalId(npcData.deathItem);
    });

  if (deathItemId == 0) {
    spdlog::info("EvaluateDeathItem {:x} - No death item found, skipping add",
                 GetFormId());
    return {};
  }

  espm::LookupResult deathItemLookupRes =
    loader.GetBrowser().LookupById(deathItemId);
  if (!deathItemLookupRes.rec) {
    spdlog::error("EvaluateDeathItem {:x} - Death item {:x} not found in espm",
                  GetFormId(), deathItemId);
    return {};
  }

  auto deathItemLvli = espm::Convert<espm::LVLI>(deathItemLookupRes.rec);
  if (!deathItemLvli) {
    spdlog::error("EvaluateDeathItem {:x} - Expected death item type to be "
                  "LVLI, but got {}",
                  GetFormId(), deathItemLookupRes.rec->GetType().ToString());
    return {};
  }

  const auto kCountMult = 1;
  auto map = LeveledListUtils::EvaluateListRecurse(
    loader.GetBrowser(), deathItemLookupRes, kCountMult,
    LeveledListUtils::kPlayerCharacterLevel, nullptr,
    &GetParent()->scriptAddedForms);
  return map;
}

void MpActor::ModifyActorValuePercentage(espm::ActorValue av,
                                         float percentageDelta,
                                         MpActor* aggressor)
{
  ActorValues currentActorValues = GetChangeForm().actorValues;
  switch (av) {
    case espm::ActorValue::Health:
      currentActorValues.healthPercentage =
        CropValue(currentActorValues.healthPercentage + percentageDelta);
      break;
    case espm::ActorValue::Stamina:
      currentActorValues.staminaPercentage =
        CropValue(currentActorValues.staminaPercentage + percentageDelta);
      break;
    case espm::ActorValue::Magicka:
      currentActorValues.magickaPercentage =
        CropValue(currentActorValues.magickaPercentage + percentageDelta);
      break;
    default:
      return;
  }

  NetSetPercentages(currentActorValues, aggressor,
                    std::vector<espm::ActorValue>{ av });
}

void MpActor::BeforeDestroy()
{
  ReleaseHostedActors();
  InvalidateRuntimeIdentity();
  EndValuesOverTime(false); // Thornswood #8391: their timers go with it.
  for (auto& sink : pImpl->destroyEventSinks) {
    sink->BeforeDestroy(*this);
  }

  MpObjectReference::BeforeDestroy();
}

void MpActor::Init(WorldState* worldState, uint32_t formId, bool hasChangeForm)
{
  MpObjectReference::Init(worldState, formId, hasChangeForm);

  if (worldState->HasEspm()) {
    auto& espm = worldState->GetEspm();
    EnsureTemplateChainEvaluated(espm);
    EnsureBaseContainerAdded(espm); // template chain needed here

    // TODO: implement "gearedUpWeapons" flag
    EquipBestWeapon();
  }
}

std::optional<float> MpActor::AskBeforeDeath(MpActor* killer)
{
  DyingEvent dyingEvent(this, killer,
                        ChangeForm().actorValues.healthPercentage);
  if (dyingEvent.Fire(GetParent())) {
    return std::nullopt;
  }
  const float kept = dyingEvent.GetKeptHealthPercentage();
  if (!(kept > 0.f)) {
    // Only when the health before the blow was already nothing and the
    // listener wrote no other: there is no health to keep the actor at.
    spdlog::warn("MpActor::AskBeforeDeath {:x} - onDying refused the death "
                 "with no health to keep, so it goes ahead",
                 GetFormId());
    return std::nullopt;
  }
  return kept;
}

void MpActor::Kill(MpActor* killer, bool shouldTeleport)
{
  if (IsGodMode())
    return;
  spdlog::trace("MpActor::Kill {:x} - killer is {:x}", GetFormId(),
                killer ? killer->GetFormId() : 0);

  auto& changeForm = ChangeForm();
  const float healthPercentageBeforeDeath =
    changeForm.actorValues.healthPercentage;
  const float magickaPercentageBeforeDeath =
    changeForm.actorValues.magickaPercentage;
  const float staminaPercentageBeforeDeath =
    changeForm.actorValues.staminaPercentage;

  // Keep in sync with MpActor::SetIsDead
  const auto keepAlive = GetParent()->LookupFormById(GetFormId());
  const auto keepKiller = killer
    ? killer->GetParent()->LookupFormById(killer->GetFormId()) : nullptr;
  if (killer && keepKiller.get() != killer) return;
  const auto killerLife = killer ? killer->GetRuntimeLifeIdentity() : 0;

  // Thornswood #4507. A killmove held for this death was sent before the
  // zero (NetSetPercentages); one held but not used ends here.
  pImpl->pendingKillMove.reset();

  if (!SendAndSetDeathState(true, shouldTeleport)) return;

  const auto runtimeIdentity = GetRuntimeIdentity();
  // A removed or reassigned killer cannot attribute this death to its new life.
  if (killer && (!killer->HasRuntimeIdentity(killer->GetRuntimeIdentity()) ||
                 killer->GetRuntimeLifeIdentity() != killerLife)) killer = nullptr;
  DeathEvent deathEvent(this, killer, healthPercentageBeforeDeath,
                        magickaPercentageBeforeDeath,
                        staminaPercentageBeforeDeath);
  deathEvent.Fire(GetParent());

  if (HasRuntimeIdentity(runtimeIdentity))
    SendDeathToScripts(keepKiller.get(), killerLife);
  if (HasRuntimeIdentity(runtimeIdentity)) {
    GetParent()->GetMagicEffectScripts().EndOnDeath(GetFormId());
  }
  if (HasRuntimeIdentity(runtimeIdentity)) AddDeathItem(runtimeIdentity);
}

// THORNSWOOD (Thornswood #9953). The game tells an actor's scripts, its quest
// aliases' and those of the effects on it that it is dying and then that it
// is dead, each with who did it, None for nobody. The server told them
// nothing, so a gate that a dungeon's enemies open as they die stayed shut.
void MpActor::SendDeathToScripts(MpForm* killer, uint64_t killerLife)
{
  const auto runtimeIdentity = GetRuntimeIdentity();
  // A script that heard the first may have raised or removed either one.
  const auto who = [&]() -> MpActor* {
    const auto by = killer ? killer->AsActor() : nullptr;
    return by && by->GetRuntimeLifeIdentity() == killerLife &&
        by->HasRuntimeIdentity(by->GetRuntimeIdentity())
      ? by
      : nullptr;
  };
  auto by = who();
  VarValue arg = by ? by->ToVarValue() : VarValue::None();
  SendPapyrusEvent("OnDying", &arg, 1, by);
  if (HasRuntimeIdentity(runtimeIdentity) && IsDead()) {
    by = who();
    arg = by ? by->ToVarValue() : VarValue::None();
    SendPapyrusEvent("OnDeath", &arg, 1, by);
  }
}

void MpActor::SetPendingKillMove(uint32_t killerId, uint32_t idleId)
{
  pImpl->pendingKillMove = Impl::PendingKillMove{ killerId, idleId };
}

void MpActor::ClearPendingKillMove()
{
  pImpl->pendingKillMove.reset();
}

// Thornswood #4507. The death goes through (mp.onDying let it), so the pair
// goes to everybody who sees the target, the target's and the killer's own
// machines included, before the zero and before the death: each machine
// knows the death comes by the pair when they arrive. Reliable messages to
// one machine arrive in the order they were sent.
void MpActor::SendPendingKillMove(MpActor& killer)
{
  const auto killMove = pImpl->pendingKillMove;
  pImpl->pendingKillMove.reset();
  if (!killMove || killMove->killerId != killer.GetFormId()) {
    return;
  }
  KillMoveMessage message;
  message.idx = killer.GetIdx();
  message.targetIdx = GetIdx();
  message.idle = killMove->idleId;
  std::set<Networking::UserId> recipients;
  auto sendTo = [&](MpActor& actor) {
    const auto user = actor.GetUserId();
    if (user != Networking::InvalidUserId && recipients.insert(user).second) {
      actor.SendToUser(message, true);
    }
  };
  VisitCurrentActorListeners(sendTo);
  sendTo(*this);
  sendTo(killer);
  spdlog::trace("MpActor::SendPendingKillMove {:x} - killmove {:x} by {:x} "
                "sent to {} machines",
                GetFormId(), killMove->idleId, killer.GetFormId(),
                recipients.size());
}

void MpActor::RespawnWithDelay(bool shouldTeleport)
{
  spdlog::trace("MpActor::RespawnWithDelay {:x} - isRespawning: {}",
                GetFormId(), pImpl->isRespawning);

  if (pImpl->isRespawning ||
      (pImpl->hostedAuthorityReleased && !IsServerControlled())) {
    return;
  }
  uint32_t formId = GetFormId();
  if (auto worldState = GetParent()) {
    float respawnTime = GetRespawnTime();
    auto time = Viet::TimeUtils::To<std::chrono::milliseconds>(respawnTime);
    if (IsServerControlled()) {
      const auto epoch = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
      int64_t deadline = 0;
      const auto dump = ChangeForm().dynamicFields.GetValueDump("_skympServerRespawnAt");
      const auto saved = nlohmann::json::parse(dump);
      const auto maxDeadline = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::duration::max()).count() - 86400000;
      if (!saved.is_null()) {
        if (!saved.is_number_integer() || saved < 0 || saved > maxDeadline)
          throw std::runtime_error("Invalid persisted NPC respawn deadline");
        deadline = saved.get<int64_t>();
      }
      if (deadline <= 0) {
        if (time.count() < 0 || time.count() > maxDeadline - epoch)
          throw std::runtime_error("Invalid NPC respawn interval");
        deadline = epoch + time.count();
        SetPropertyValueDump("_skympServerRespawnAt", std::to_string(deadline), false, false);
      }
      time = std::chrono::milliseconds(std::max<int64_t>(0, deadline - epoch));
    }
    pImpl->isRespawning = true;
    const auto respawnTimerIndex = ++pImpl->respawnTimerIndex;
    const auto runtimeIdentity = GetRuntimeIdentity();
    const std::weak_ptr<MpForm> lifetime = worldState->LookupFormById(formId);
    worldState->SetTimer(time).Then([worldState, this, formId, shouldTeleport,
                                     respawnTimerIndex, runtimeIdentity, lifetime,
                                     respawnTime](Viet::Void) {
      const auto keepAlive = lifetime.lock();
      if (keepAlive.get() == this && HasRuntimeIdentity(runtimeIdentity) &&
          IsDead() && IsRespawning()) {
        bool isLatestRespawn = respawnTimerIndex == pImpl->respawnTimerIndex;
        if (isLatestRespawn) {
          // This is implemented here, not in MpActor::Respawn because we don't
          // want inventory to be re-added in case of artificial resurrect from
          // the gamemode

          // This will do nothing if death item resolved to no items
          auto deathItem = EvaluateDeathItem();
          if (!deathItem.empty()) {
            if (!worldState->HasEspm()) {
              spdlog::error(
                "MpActor::RespawnWithDelay {:x} - no espm attached",
                GetFormId());
            } else {
              Inventory inventory = GetInventory();
              Inventory inventoryToKeep;
              for (auto& entry : inventory.entries) {
                // An item that is its own reference (Thornswood #8404) is
                // not the base container's either: a quest put it there.
                if (worldState->HasKeyword(entry.baseId, "SweetCantDrop") ||
                    entry.reference) {
                  inventoryToKeep.entries.push_back(entry);
                }
              }
              EditChangeForm(
                [&](MpChangeForm& changeForm) {
                  changeForm.inv = inventoryToKeep;
                  changeForm.baseContainerAdded = false;
                },
                Mode::NoRequestSave);
              EnsureBaseContainerAdded(worldState->GetEspm());
              // Inventory publication can detach the host or reload this body.
              // The old return must not revive the new authority session.
              if (!HasRuntimeIdentity(runtimeIdentity) || !IsDead() ||
                  !IsRespawning() || respawnTimerIndex != pImpl->respawnTimerIndex)
                return;
            }
          }

          // Do actual respawn. One line for each that comes back, not three
          // (Thornswood #10742).
          spdlog::info("MpActor::RespawnWithDelay {:x} - finally, respawn "
                       "after {} seconds, death item of {} item(s)",
                       GetFormId(), respawnTime, deathItem.size());
          Respawn(shouldTeleport);
        }
      }
    });
  }
}

void MpActor::Respawn(bool shouldTeleport)
{
  if (IsDead() == false) {
    return;
  }
  pImpl->isRespawning = false;

  RespawnEvent respawnEvent(this, shouldTeleport);
  respawnEvent.Fire(GetParent());
}

void MpActor::Teleport(const LocationalData& position)
{
  TeleportMessage msg;
  msg.idx = GetIdx();
  std::copy(&position.pos[0], &position.pos[0] + 3, std::begin(msg.pos));
  std::copy(&position.rot[0], &position.rot[0] + 3, std::begin(msg.rot));
  msg.worldOrCell = position.cellOrWorldDesc.ToFormId(GetParent()->espmFiles);
  msg.teleportSeq = NumberTeleportForOwnClient();
  GetActorToSendTo().SendToUser(msg, true);

  SetCellOrWorldObsolete(position.cellOrWorldDesc);
  SetPos(position.pos);
  SetAngle(position.rot);
}

void MpActor::CarryWithFerry(const NiPoint3& position)
{
  if (!IsCreatedAsPlayer() || IsDead() || IsDisabled() || IsDeleted() ||
      IsRaceMenuOpen() || GetUserId() == Networking::InvalidUserId ||
      !std::isfinite(position.x) || !std::isfinite(position.y) ||
      !std::isfinite(position.z) || (position - GetPos()).Length() > 4096.f) {
    throw std::invalid_argument("Invalid ferry passenger translation");
  }
  if (position == GetPos()) return;
  // The owner acknowledges the same fence as an ordinary teleport, but the
  // client applies this as a same-world position update, without the loading
  // and ragdoll sequence of a door or world-space transition.
  const auto sequence = NumberTeleportForOwnClient();
  if (!sequence) return;
  SetPos(position, SetPosMode::CalledByUpdateMovement);
  auto move = GetServerMovementMessage();
  move.data.moveSeq = NumberRelayedMove();
  move.data.settled = true;
  VisitCurrentActorListeners([&](MpActor& listener) {
    if (&listener != this && listener.GetUserId() != Networking::InvalidUserId) {
      listener.SendToUser(move, true);
    }
  });
  UpdatePropertyMessage owner;
  owner.idx = GetIdx();
  owner.refrId = GetFormId();
  owner.propName = "ferryCarryPose";
  owner.dataDump = nlohmann::json{{"pos", move.data.pos},
    {"worldOrCell", move.data.worldOrCell}, {"teleportSeq", *sequence}}.dump();
  SendToUser(owner, true);
}

void MpActor::RememberSwing()
{
  pImpl->staminaAtSwing =
    ChangeForm().actorValues.staminaPercentage * GetMaximumValues().stamina;
}

float MpActor::GetStaminaAtSwing() const
{
  return pImpl->staminaAtSwing.value_or(
    ChangeForm().actorValues.staminaPercentage * GetMaximumValues().stamina);
}

void MpActor::StandStill()
{
  SetIsBlockActive(false);
  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsBlocking, false);
  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSprinting,
                           false);
  SetAnimationVariableBool(AnimationVariableBool::kVariable_bInJumpState,
                           false);
  auto move = GetServerMovementMessage();
  move.data.moveSeq = NumberRelayedMove();
  move.data.settled = true;
  SendServerStateToObservers(move, true);
}

std::optional<uint32_t> MpActor::NumberTeleportForOwnClient()
{
  SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSprinting,
                           false);
  auto worldState = GetParent();
  if (!worldState || GetUserId() == Networking::InvalidUserId) {
    return std::nullopt;
  }
  // Numbers come from the WorldState so they never repeat in one server run,
  // even when a connection is moved from one actor to another.
  pImpl->falls.Discard();
  pImpl->newestTeleportSeq = ++worldState->lastTeleportSeq;
  return pImpl->newestTeleportSeq;
}

bool MpActor::IsSentBeforeNewestTeleport(
  std::optional<uint32_t> carriedOut) const
{
  return carriedOut.has_value() && *carriedOut < pImpl->newestTeleportSeq;
}

void MpActor::ForgetTeleportsForOwnClient()
{
  pImpl->newestTeleportSeq = 0;
}

bool MpActor::TakeClientMove(Networking::UserId userId,
                             std::optional<uint32_t> moveSeq)
{
  if (!moveSeq.has_value()) {
    return true;
  }
  if (userId == pImpl->lastMoveUser && *moveSeq <= pImpl->lastMoveSeq) {
    return false;
  }
  pImpl->lastMoveUser = userId;
  pImpl->lastMoveSeq = *moveSeq;
  return true;
}

void MpActor::ForgetClientMoves()
{
  pImpl->lastMoveUser = Networking::InvalidUserId;
  pImpl->lastMoveSeq = 0;
  pImpl->falls = {};
}

uint32_t MpActor::NumberRelayedMove()
{
  // At most one a client tick for one actor: 130 ms apart while it changes,
  // so this does not wrap in a server run.
  return ++pImpl->lastRelayedMoveSeq;
}

void MpActor::SetSpawnPoint(const LocationalData& position)
{
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.spawnPoint = position; });
}

LocationalData MpActor::GetSpawnPoint() const
{
  auto formId = GetFormId();

  if (!IsCreatedAsPlayer()) {
    if (formId < 0xff000000) {
      return GetEditorLocationalData();
    }
  }
  return ChangeForm().spawnPoint;
}

LocationalData MpActor::GetEditorLocationalData() const
{
  auto formId = GetFormId();
  auto worldState = GetParent();

  if (!worldState || !worldState->HasEspm()) {
    throw std::runtime_error("MpActor::GetEditorLocation can only be used "
                             "with actors attached to a valid world state");
  }

  auto data = espm::GetData<espm::ACHR>(formId, worldState);
  auto lookupRes = worldState->GetEspm().GetBrowser().LookupById(formId);

  // TODO: Angles are probably messed up here (radians/degrees)

  NiPoint3 pos;
  NiPoint3 rot;
  uint32_t worldOrCell = 0x0000003c;

  if (!lookupRes.rec) {
    spdlog::error("MpActor::GetEditorLocationalData {:x} - lookupRes.rec was "
                  "nullptr, using current location as spawn point",
                  formId);

    pos = this->GetPos();
    rot = this->GetAngle();
    worldOrCell = this->GetCellOrWorld().ToFormId(worldState->espmFiles);
  } else if (!data.loc) {
    spdlog::error("MpActor::GetEditorLocationalData {:x} - data.loc was "
                  "nullptr, using current location as spawn point",
                  formId);

    pos = this->GetPos();
    rot = this->GetAngle();
    worldOrCell = this->GetCellOrWorld().ToFormId(worldState->espmFiles);
  } else {
    pos = LocationalDataUtils::GetPos(data.loc);
    rot = LocationalDataUtils::GetRot(data.loc);
    worldOrCell = LocationalDataUtils::GetWorldOrCell(
      worldState->GetEspm().GetBrowser(), lookupRes);
  }

  return LocationalData{
    pos, rot, FormDesc::FromFormId(worldOrCell, worldState->espmFiles)
  };
}

const float MpActor::GetRespawnTime() const
{
  return ChangeForm().spawnDelay;
}

void MpActor::SetRespawnTime(float time)
{
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.spawnDelay = time; });
}

void MpActor::SetIsDead(bool isDead)
{
  if (isDead && IsGodMode())
    return;
  const auto formId = GetFormId();
  const auto keepAlive = GetParent() ? GetParent()->LookupFormById(formId) : nullptr;
  spdlog::trace("MpActor::SetIsDead {:x} - isDead: {}", formId, isDead);

  constexpr bool kShouldTeleport = false;

  if (isDead) {
    if (IsDead() == false) {
      auto& changeForm = ChangeForm();
      const float healthPercentageBeforeDeath =
        changeForm.actorValues.healthPercentage;
      const float magickaPercentageBeforeDeath =
        changeForm.actorValues.magickaPercentage;
      const float staminaPercentageBeforeDeath =
        changeForm.actorValues.staminaPercentage;

      // Keep in sync with MpActor::Kill
      if (!SendAndSetDeathState(isDead, kShouldTeleport)) return;

      const auto runtimeIdentity = GetRuntimeIdentity();
      DeathEvent deathEvent(this, nullptr, healthPercentageBeforeDeath,
                            magickaPercentageBeforeDeath,
                            staminaPercentageBeforeDeath);
      deathEvent.Fire(GetParent());

      if (HasRuntimeIdentity(runtimeIdentity))
        SendDeathToScripts(nullptr, 0);
      if (HasRuntimeIdentity(runtimeIdentity)) {
        GetParent()->GetMagicEffectScripts().EndOnDeath(formId);
      }
      if (HasRuntimeIdentity(runtimeIdentity)) AddDeathItem(runtimeIdentity);

      spdlog::trace("MpActor::SetIsDead {:x} - actor is now dead",
                    formId);
    } else {
      spdlog::trace("MpActor::SetIsDead {:x} - actor is already dead",
                    formId);
    }
  } else {
    // same as SendAndSetDeathState but resets isRespawning flag
    Respawn(kShouldTeleport);
    spdlog::trace("MpActor::SetIsDead {:x} - actor is now alive", formId);
  }
}

void MpActor::RestoreActorValue(espm::ActorValue av, float value)
{
  if (av == espm::ActorValue::Health && IsRisen()) {
    DamageActorValue(av, value); // Thornswood #10494: healing burns the dead.
    return;
  }
  ModifyActorValuePercentage(
    av, std::abs(value) / GetMaximumValues().GetValue(av));
}

void MpActor::DamageActorValue(espm::ActorValue av, float value,
                               MpActor* aggressor)
{
  ModifyActorValuePercentage(
    av, -std::abs(value) / GetMaximumValues().GetValue(av), aggressor);
}

void MpActor::RefreshPlayerBase()
{
  if (GetBaseId() != 0x7 || !GetParent() || !GetParent()->HasEspm()) return;
  RefreshPlayerBase(GetBaseValues());
}

void MpActor::RefreshPlayerBase(const BaseActorValues& base)
{
  // Saved percentages and active effects describe the same character before
  // and after this rule change. Keep them, and only replace the raw bases.
  EditChangeForm([&](MpChangeForm& form) {
    auto& values = form.actorValues;
    values.health = base.health;
    values.stamina = base.stamina;
    values.magicka = base.magicka;
    if (!form.activeMagicEffects.Has(espm::ActorValue::HealRate))
      values.healRate = base.healRate;
    if (!form.activeMagicEffects.Has(espm::ActorValue::MagickaRate))
      values.magickaRate = base.magickaRate;
    if (!form.activeMagicEffects.Has(espm::ActorValue::StaminaRate) &&
        !(IsBlockActive() && GetParent()->HasEspmFile("SweetPie.esp")))
      values.staminaRate = base.staminaRate;
  }, Mode::NoRequestSave);
}

BaseActorValues MpActor::GetBaseValues() const
{
  auto values = GetRecordValues();
  values.health = GetNpcHealthFrom(values.health);
  return values;
}

int MpActor::GetNpcDifficultyTier() const
{
  if (!IsServerControlled()) return 0;
  const auto saved = nlohmann::json::parse(
    GetDynamicFields().GetValueDump("_skympNpcDifficultyTier"));
  if (saved.is_null()) return 0;
  if (!saved.is_number_integer() || saved < 0 || saved > kMaxNpcDifficultyTier)
    throw std::runtime_error("Invalid NPC difficulty tier");
  return saved.get<int>();
}

void MpActor::SetNpcDifficultyTier(int tier)
{
  if (tier < 0 || tier > kMaxNpcDifficultyTier || !IsServerControlled() ||
      IsCreatedAsPlayer() ||
      GetProfileId() >= 0 || GetUserId() != Networking::InvalidUserId)
    throw std::invalid_argument("Difficulty tier requires a server owned NPC and tier 0..5");
  SetPropertyValueDump("_skympNpcDifficultyTier", std::to_string(tier), false, false);
}

float MpActor::GetNpcHealthFrom(float recordHealth) const
{
  if (const auto own = GetNpcOwnHealth()) {
    return *own;
  }
  static constexpr float values[kMaxNpcDifficultyTier + 1] = {
    1.f, 1.f, 1.25f, 1.5f, 2.f, 2.5f
  };
  return recordHealth * values[GetNpcDifficultyTier()] *
    GetNpcCombatStats().first;
}

float MpActor::GetNpcDamageMultiplier() const
{
  static constexpr float values[kMaxNpcDifficultyTier + 1] = {
    1.f, 1.f, 1.1f, 1.2f, 1.35f, 1.5f
  };
  return values[GetNpcDifficultyTier()] * GetNpcCombatStats().second;
}

namespace {
constexpr const char* kNpcCombatStatsProperty = "_skympNpcCombatStats";

float NpcCombatMultiplierOf(const nlohmann::json& stats, const char* key)
{
  if (!stats.contains(key)) {
    return 1.f;
  }
  const auto& value = stats.at(key);
  if (!value.is_number()) {
    throw std::invalid_argument(std::string(key) + " must be a number");
  }
  const float number = value.get<float>();
  if (!std::isfinite(number) ||
      number < MpActor::kMinNpcCombatMultiplier ||
      number > MpActor::kMaxNpcCombatMultiplier) {
    throw std::invalid_argument(std::string(key) +
                                " must be from 0.1 to 100");
  }
  return number;
}

std::optional<float> NpcOwnHealthOf(const nlohmann::json& stats)
{
  if (!stats.contains("health")) {
    return std::nullopt;
  }
  const auto& value = stats.at("health");
  if (!value.is_number()) {
    throw std::invalid_argument("health must be a number");
  }
  const float number = value.get<float>();
  if (!std::isfinite(number) || number < MpActor::kMinNpcOwnHealth ||
      number > MpActor::kMaxNpcOwnHealth) {
    throw std::invalid_argument("health must be from 1 to 100000");
  }
  return number;
}
}

namespace {
constexpr const char* kRisenProperty = "_skympRisen";
}

void MpActor::SetRisen(bool risen)
{
  SetPropertyValueDump(kRisenProperty, risen ? "true" : "null", false, false);
}

bool MpActor::IsRisen() const
{
  return GetDynamicFields().GetValueDump(kRisenProperty) == "true";
}

bool MpActor::CanHarm(const MpActor& target) const
{
  constexpr uint32_t kActorTypeUndead = 0x13796; // Skyrim.esm
  return !IsRisen() || !target.GetParent() || !target.GetParent()->HasEspm() ||
    !PerkEntryPoints::HasKeyword(target, kActorTypeUndead);
}

void MpActor::SetNpcCombatStats(const nlohmann::json& stats)
{
  if (!IsServerControlled() || IsCreatedAsPlayer() || GetProfileId() >= 0 ||
      GetUserId() != Networking::InvalidUserId) {
    throw std::invalid_argument("Combat stats require a server owned NPC");
  }
  if (stats.is_null()) {
    SetPropertyValueDump(kNpcCombatStatsProperty, "null", false, false);
    return;
  }
  if (!stats.is_object()) {
    throw std::invalid_argument("Combat stats must be an object or null");
  }
  for (const auto& [key, value] : stats.items()) {
    if (key != "healthMultiplier" && key != "damageMultiplier" &&
        key != "health") {
      throw std::invalid_argument("Unknown combat stat " + key);
    }
  }
  if (stats.contains("health") && stats.contains("healthMultiplier")) {
    throw std::invalid_argument(
      "Combat stats take health or healthMultiplier, not both");
  }
  nlohmann::json saved = {
    { "healthMultiplier", NpcCombatMultiplierOf(stats, "healthMultiplier") },
    { "damageMultiplier", NpcCombatMultiplierOf(stats, "damageMultiplier") }
  };
  if (const auto own = NpcOwnHealthOf(stats)) {
    saved["health"] = *own;
  }
  SetPropertyValueDump(kNpcCombatStatsProperty, saved.dump(), false, false);
}

std::pair<float, float> MpActor::GetNpcCombatStats() const
{
  if (!IsServerControlled()) return { 1.f, 1.f };
  const auto saved = nlohmann::json::parse(
    GetDynamicFields().GetValueDump(kNpcCombatStatsProperty), nullptr, false);
  if (!saved.is_object()) return { 1.f, 1.f };
  return { NpcCombatMultiplierOf(saved, "healthMultiplier"),
           NpcCombatMultiplierOf(saved, "damageMultiplier") };
}

std::optional<float> MpActor::GetNpcOwnHealth() const
{
  if (!IsServerControlled()) return std::nullopt;
  const auto saved = nlohmann::json::parse(
    GetDynamicFields().GetValueDump(kNpcCombatStatsProperty), nullptr, false);
  if (!saved.is_object()) return std::nullopt;
  return NpcOwnHealthOf(saved);
}

BaseActorValues MpActor::GetMaximumValues() const
{
  /*
    THORNSWOOD PATCH (Thornswood #8408). A Peak Value Modifier effect
    (Fortify Health, Ravage Health) moves the value's maximum for its
    duration. The maximum is never under 1, so a percentage of it is always
    a number.
  */
  BaseActorValues values = GetBaseValues();
  for (const auto& [id, held] : pImpl->heldValueChanges) {
    switch (held.av) {
      case espm::ActorValue::Health:
        values.health += held.maxDelta;
        break;
      case espm::ActorValue::Stamina:
        values.stamina += held.maxDelta;
        break;
      case espm::ActorValue::Magicka:
        values.magicka += held.maxDelta;
        break;
      default:
        break;
    }
  }
  // Thornswood #9919. What scripts hold on it (ModActorValue).
  auto modded = [&](espm::ActorValue av) {
    const auto it = pImpl->scriptValueMods.find(av);
    return it == pImpl->scriptValueMods.end() ? 0.f : it->second;
  };
  values.health += modded(espm::ActorValue::Health);
  values.stamina += modded(espm::ActorValue::Stamina);
  values.magicka += modded(espm::ActorValue::Magicka);
  // The same relative additions the owner applies to the base, including
  // vitality and needs. Staff base rules must not replace earned values.
  if (GetBaseId() == 0x7) {
    const auto& adds = GetGamemodeValueAdds();
    auto relative = [&](espm::ActorValue av) {
      const auto it = adds.find(av);
      return it == adds.end() ? 0.f : it->second;
    };
    values.health += relative(espm::ActorValue::Health);
    values.stamina += relative(espm::ActorValue::Stamina);
    values.magicka += relative(espm::ActorValue::Magicka);
  }
  values.health = std::max(values.health, 1.f);
  values.stamina = std::max(values.stamina, 1.f);
  values.magicka = std::max(values.magicka, 1.f);
  return values;
}

bool MpActor::DropItem(const uint32_t baseId, const Inventory::Entry& entry)
{
  if (!IsCreatedAsPlayer() && entry.npcEquipment.value_or(false))
    throw std::runtime_error("Inherited NPC equipment cannot be dropped");
  // THORNSWOOD (Thornswood #8424). The game refuses to drop an item a
  // running quest keeps as a quest object. The client dropped it on its own
  // screen first, and is answered as for any drop the engine refuses.
  if (auto world = GetParent();
      world && world->GetQuests().HasQuestObject({ entry })) {
    throw std::runtime_error(
      fmt::format("MpActor::DropItem {:x} - {:x} is a quest object, which "
                  "is not dropped",
                  GetFormId(), *entry.reference));
  }
  constexpr float kDeletionTimeSeconds = 2 * 60;
  constexpr size_t kDroppedItemsQueueMax = 10;

  auto worldState = GetParent();

  // THORNSWOOD (Thornswood #8348). The limit is the world's
  // (WorldState::numDrops), not a static of this function shared by every
  // world in the process, where a test could not reach it.
  if (worldState->numDrops > WorldState::kMaxDrops) {
    spdlog::warn(
      "MpActor::DropItem - Too many item drops, server restart needed");
    return false;
  }

  constexpr uint32_t kGold001 = 0x0000000f;
  if (baseId == kGold001) {
    spdlog::warn("MpActor::DropItem {:x} - Attempt to drop Gold001 by actor",
                 GetFormId());
    return false;
  }

  // THORNSWOOD (Thornswood #8405, #8406). What can refuse the drop is asked
  // before the gamemode is: that the dropper holds the entry, and that it is
  // something PlaceAtMe can put on the ground, a record of the load order
  // and not an explosion. A record that was not there used to be read
  // through a null pointer below.
  CheckCanGive({ entry });

  espm::LookupResult lookupRes =
    worldState->GetEspm().GetBrowser().LookupById(baseId);
  if (!lookupRes.rec) {
    spdlog::warn("MpActor::DropItem {:x} - {:#x} has no record in the load "
                 "order, so there is nothing to put on the ground",
                 GetFormId(), baseId);
    return false;
  }
  if (lookupRes.rec->GetType() == "EXPL") {
    spdlog::warn("MpActor::DropItem {:x} - {:#x} is an explosion, which "
                 "can't be put on the ground",
                 GetFormId(), baseId);
    return false;
  }

  const int count = entry.count;

  DropItemEvent dropEvent(GetFormId(), baseId, count);
  bool success = dropEvent.Fire(GetParent());

  if (!success) {
    spdlog::info("MpActor::DropItem {:x} - blocked by MpApiDropItem "
                 "(baseId={:x}, count={})",
                 GetFormId(), baseId, count);
    return false;
  }

  // The gamemode's handlers run in between and may change the pack, so it is
  // read again before anything is placed: the entry leaves the pack after
  // the placing, which must then not be refused.
  CheckCanGive({ entry });

  std::string editorId =
    lookupRes.rec->GetEditorId(worldState->GetEspmCache());

  spdlog::trace("MpActor::DropItem - dropping {}", editorId);

  // THORNSWOOD (Thornswood #8404). An item that is its own reference is
  // put down as itself: its reference goes back into the world where the
  // dropper stands, rather than a new reference of its base. It is told
  // first that it lies in the world, so leaving the pack is not taken for
  // being used up (NoteLostItems).
  if (entry.reference) {
    auto item = std::dynamic_pointer_cast<MpObjectReference>(
      worldState->LookupFormById(*entry.reference));
    if (!item || item->IsDeleted()) {
      throw std::runtime_error(
        fmt::format("MpActor::DropItem {:x} - the pack's item {:x} has no "
                    "reference to put down",
                    GetFormId(), *entry.reference));
    }
    worldState->SetItemHolder(*entry.reference, 0);
    RemoveItems({ entry });
    Inventory::ExtraData extra = entry;
    extra.worn_ = std::nullopt;
    extra.wornLeft = std::nullopt;
    item->SetPickupExtra(extra);
    item->SetCellOrWorld(GetCellOrWorld());
    item->SetPos(GetPos());
    if (IsCreatedAsPlayer()) {
      item->SetDroppedBy(GetFormId());
    }
    item->Enable();
    SendContainerChanged(*entry.reference, 0, GetFormId());
    return true;
  }

  PapyrusObjectReference papyrusObjectReference;
  auto baseForm = VarValue(std::make_shared<EspmGameObject>(lookupRes));
  auto aCount = VarValue(count);
  auto aForcePersist = VarValue(false);
  auto aInitiallyDisabled = VarValue(false);

  // THORNSWOOD PATCH (Thornswood #6718). Whose drop it is, so the dropper's
  // own client makes it theirs (PartOne, droppedByMe). The game's own drop
  // would have, and that is the one dropItemService deletes. Only a
  // character's: an NPC's id is a load order id and no client is an NPC.
  // Set before the drop is shown: PlaceAtMe sends the create messages.
  const bool byCharacter = IsCreatedAsPlayer();
  const uint32_t dropperId = GetFormId();
  VarValue placedObjectWrap = papyrusObjectReference.PlaceAtMeBeforeShown(
    this->ToVarValue(),
    { baseForm, aCount, aForcePersist, aInitiallyDisabled },
    [byCharacter, dropperId](MpObjectReference& placed) {
      if (byCharacter) {
        placed.SetDroppedBy(dropperId);
      }
    });
  MpObjectReference* placedObject =
    GetFormPtr<MpObjectReference>(placedObjectWrap);

  // THORNSWOOD (Thornswood #8406). The entry leaves the pack only once it
  // lies on the ground. It used to leave first, so a drop PlaceAtMe could
  // not place was lost from both, and drops were then turned off for
  // everybody until a restart. Now that drop alone is refused, and the pack
  // keeps it.
  if (!placedObject) {
    spdlog::error("MpActor::DropItem {:x} - {} ({:#x}) could not be placed "
                  "(PlaceAtMe says why above); the pack keeps it",
                  GetFormId(), editorId, baseId);
    return false;
  }

  RemoveItems({ entry });
  placedObject->SetCount(count);

  // The placed reference carries the dropped entry's extra, so the pickup
  // gives back the same piece. Worn flags stay with the actor.
  Inventory::ExtraData extra = entry;
  extra.worn_ = std::nullopt;
  extra.wornLeft = std::nullopt;
  if (!Inventory::Entry(baseId, count, extra)
         .EqualExceptCount(Inventory::Entry(baseId, count))) {
    placedObject->SetPickupExtra(extra);
  }

  uint32_t droppedItemFormId = placedObject->GetFormId();

  // Filter our dropped items queue
  pImpl->droppedItemsQueue.erase(
    std::remove_if(
      pImpl->droppedItemsQueue.begin(), pImpl->droppedItemsQueue.end(),
      [worldState](const std::pair<uint32_t, MpObjectReference*>& pair) {
        auto [referenceFormId, reference] = pair;
        bool referenceAlive =
          reference == worldState->LookupFormById(referenceFormId).get();
        if (!referenceAlive) {
          return true;
        }
        if (reference->IsDeleted() || reference->IsHarvested()) {
          return true;
        }
        return false;
      }),
    pImpl->droppedItemsQueue.end());

  while (!pImpl->droppedItemsQueue.empty() &&
         pImpl->droppedItemsQueue.size() >= kDroppedItemsQueueMax) {
    auto [referenceFormId, reference] = pImpl->droppedItemsQueue.front();
    bool referenceAlive =
      reference == worldState->LookupFormById(referenceFormId).get();
    if (referenceAlive) {
      if (!reference->IsDeleted()) {
        spdlog::trace("MpActor::DropItem - deleting previously dropped {}",
                      editorId);
        reference->Delete();
      } else {
        spdlog::warn("MpActor::DropItem - reference in queue was deleted");
      }
    } else {
      spdlog::warn("MpActor::DropItem - reference in queue was invalidated");
    }
    pImpl->droppedItemsQueue.erase(pImpl->droppedItemsQueue.begin());
  }

  pImpl->droppedItemsQueue.push_back(
    std::make_pair(droppedItemFormId, placedObject));

  // THORNSWOOD PATCH (Thornswood #3498). The deletion time is saved with the
  // reference and its timer set again after a restart (MpObjectReference::
  // SetDeleteDatetime), so a drop goes after kDeletionTimeSeconds even when
  // the server restarts in between. The timer used to live here only, and a
  // drop saved before a restart stayed in the world for good. A deleted drop
  // leaves the queue above on this actor's next drop. Drops are counted here,
  // as each one takes a form id.
  ++worldState->numDrops;
  placedObject->SetDeleteDatetime(
    worldState->GetTimerNow() +
    Viet::TimeUtils::To<std::chrono::milliseconds>(kDeletionTimeSeconds));
  return true;
}

void MpActor::NoteArrowShot(uint32_t ammoId)
{
  ++pImpl->arrowsInFlight[ammoId];
}

void MpActor::NoteShotPower(uint32_t ammoId, float power,
                            std::chrono::steady_clock::time_point at)
{
  // The game's least for an arrow let go at once (its fArrowMinPower).
  constexpr float kLeastPower = 0.35f;
  // No arrow flies longer than this before it is gone from the world.
  constexpr std::chrono::seconds kLongestFlight{ 10 };
  auto& shots = pImpl->drawnShots;
  shots.erase(std::remove_if(shots.begin(), shots.end(),
                             [&](const Impl::DrawnShot& shot) {
                               return at - shot.at > kLongestFlight;
                             }),
              shots.end());
  shots.push_back({ ammoId,
                    std::isfinite(power) ? std::clamp(power, kLeastPower, 1.f)
                                         : kLeastPower,
                    at });
}

float MpActor::TakeShotPower(uint32_t ammoId, float distance, float speed,
                             std::chrono::steady_clock::time_point now)
{
  auto& shots = pImpl->drawnShots;
  auto best = shots.end();
  float bestMiss = 0.f;
  for (auto it = shots.begin(); it != shots.end(); ++it) {
    if (it->ammoId != ammoId) {
      continue;
    }
    const float inTheAir = std::chrono::duration<float>(now - it->at).count();
    const float flight = speed > 0.f ? distance / (speed * it->power) : 0.f;
    const float miss = std::abs(inTheAir - flight);
    if (best == shots.end() || miss < bestMiss) {
      best = it;
      bestMiss = miss;
    }
  }
  if (best == shots.end()) {
    return 1.f;
  }
  const float power = best->power;
  shots.erase(best);
  return power;
}

uint32_t MpActor::ArrowsInFlight(uint32_t ammoId) const
{
  auto it = pImpl->arrowsInFlight.find(ammoId);
  return it == pImpl->arrowsInFlight.end() ? 0 : it->second;
}

bool MpActor::PlaceLandedArrow(uint32_t ammoId, const NiPoint3& pos,
                               const NiPoint3& rot)
{
  // The same time a dropped item lies before it goes (DropItem).
  constexpr float kDeletionTimeSeconds = 2 * 60;

  auto it = pImpl->arrowsInFlight.find(ammoId);
  if (it == pImpl->arrowsInFlight.end() || it->second == 0) {
    spdlog::warn("MpActor::PlaceLandedArrow {:x} - no arrow of {:#x} is in "
                 "the air, so none is put down",
                 GetFormId(), ammoId);
    return false;
  }
  if (--it->second == 0) {
    pImpl->arrowsInFlight.erase(it);
  }

  for (float v : { pos.x, pos.y, pos.z, rot.x, rot.y, rot.z }) {
    if (!std::isfinite(v)) {
      spdlog::warn("MpActor::PlaceLandedArrow {:x} - the landing of {:#x} "
                   "is not a place",
                   GetFormId(), ammoId);
      return false;
    }
  }

  auto worldState = GetParent();
  if (worldState->numDrops > WorldState::kMaxDrops) {
    spdlog::warn(
      "MpActor::PlaceLandedArrow - Too many item drops, server restart "
      "needed");
    return false;
  }

  espm::LookupResult lookupRes =
    worldState->GetEspm().GetBrowser().LookupById(ammoId);
  if (!lookupRes.rec || lookupRes.rec->GetType().ToString() != "AMMO") {
    spdlog::warn("MpActor::PlaceLandedArrow {:x} - {:#x} is no ammo",
                 GetFormId(), ammoId);
    return false;
  }

  PapyrusObjectReference papyrusObjectReference;
  auto baseForm = VarValue(std::make_shared<EspmGameObject>(lookupRes));
  // Placed where the arrow lies, turned as it lies, in the shooter's cell or
  // world (PlaceAtMe takes the shooter's), before anybody is told of it.
  VarValue placedWrap = papyrusObjectReference.PlaceAtMeBeforeShown(
    this->ToVarValue(),
    { baseForm, VarValue(1), VarValue(false), VarValue(false) },
    [&pos, &rot](MpObjectReference& placed) {
      placed.SetPos(pos);
      placed.SetAngle(rot);
    });
  MpObjectReference* placed = GetFormPtr<MpObjectReference>(placedWrap);
  if (!placed) {
    spdlog::error("MpActor::PlaceLandedArrow {:x} - {:#x} could not be "
                  "placed (PlaceAtMe says why above)",
                  GetFormId(), ammoId);
    return false;
  }
  placed->SetCount(1);
  ++worldState->numDrops;
  placed->SetDeleteDatetime(
    worldState->GetTimerNow() +
    Viet::TimeUtils::To<std::chrono::milliseconds>(kDeletionTimeSeconds));
  return true;
}

void MpActor::SetIsBlockActive(bool active)
{
  if (active == pImpl->isBlockActive) {
    return;
  }
  pImpl->isBlockActive = active;
  WorldState* worldState = GetParent();
  if (!worldState) {
    return;
  }
  const auto now = worldState->GetTimerNow();
  if (active) {
    pImpl->blockRaisedAt = now;
    pImpl->blockRaisedRested = !pImpl->blockLoweredAt ||
      now - *pImpl->blockLoweredAt >= kPerfectBlockRest;
  } else {
    pImpl->blockLoweredAt = now;
  }
}

bool MpActor::IsBlockJustRaised() const
{
  WorldState* worldState = GetParent();
  if (!worldState || !pImpl->isBlockActive || !pImpl->blockRaisedAt ||
      !pImpl->blockRaisedRested) {
    return false;
  }
  return worldState->GetTimerNow() - *pImpl->blockRaisedAt <=
    kPerfectBlockWindow;
}

bool MpActor::IsBlockActive() const
{
  return pImpl->isBlockActive && !IsFrozen();
}

const float kAngleToRadians = std::acos(-1.f) / 180.f;

NiPoint3 MpActor::GetViewDirection() const
{
  return { std::sin(GetAngle().z * kAngleToRadians),
           std::cos(GetAngle().z * kAngleToRadians), 0 };
}

void MpActor::SetActorValue(espm::ActorValue actorValue, float value)
{
  ActorValues currentActorValues = GetChangeForm().actorValues;
  switch (actorValue) {
    case espm::ActorValue::HealRate:
      currentActorValues.healRate = value;
      break;
    case espm::ActorValue::MagickaRate:
      currentActorValues.magickaRate = value;
      break;
    case espm::ActorValue::StaminaRate:
      currentActorValues.staminaRate = value;
      break;
    case espm::ActorValue::Health:
      currentActorValues.health = value;
      break;
    case espm::ActorValue::Magicka:
      currentActorValues.magicka = value;
      break;
    case espm::ActorValue::Stamina:
      currentActorValues.stamina = value;
      break;
    case espm::ActorValue::HealRateMult_or_CombatHealthRegenMultMod:
      currentActorValues.healRateMult = value;
      break;
    case espm::ActorValue::StaminaRateMult:
      currentActorValues.staminaRateMult = value;
      break;
    case espm::ActorValue::MagickaRateMult_or_CombatHealthRegenMultPowerMod:
      currentActorValues.magickaRateMult = value;
      break;
    default:
      break;
  }

  std::vector<espm::ActorValue> avFilter = { actorValue };
  NetSendChangeValues(currentActorValues, avFilter);
  EditChangeForm([&](MpChangeForm& changeForm) {
    changeForm.actorValues = currentActorValues;
  });
}

// TODO: only used in legacy MGEF implementation, remove when MGEF is rewritten
void MpActor::SetActorValues(const ActorValues& actorValues)
{
  NetSendChangeValues(actorValues, std::nullopt);
  EditChangeForm(
    [&](MpChangeForm& changeForm) { changeForm.actorValues = actorValues; });
}

void MpActor::ApplyMagicEffect(espm::Effects::Effect& effect, bool hasSweetpie,
                               bool durationOverriden, uint32_t causeId,
                               uint32_t spellId)
{
  WorldState* worldState = GetParent();
  auto data = espm::GetData<espm::MGEF>(effect.effectId, worldState).data;

  if (data.effectType == espm::MGEF::EffectType::CureDisease) {
    spdlog::trace("Curing all diseases");
    auto spells = ChangeForm().learnedSpells.GetLearnedSpells();
    for (auto spellId : spells) {
      auto spellData = espm::GetData<espm::SPEL>(spellId, worldState);
      if (spellData.spellItem->type == espm::SPEL::SpellType::Disease) {
        spdlog::trace("Curing disease {:x}", spellId);
        RemoveSpell(spellId);
      }
    }
    return;
  }

  // Thornswood #10534. An ingredient or a poison that paralyses whoever eats
  // it, or a trap's spell. One that is on again as the actor comes back
  // (durationOverriden) is none of these.
  if (const auto kind = SpellHolds::KindOf(data)) {
    const auto causeForm = worldState->LookupFormByIdNoLoad(causeId);
    MpActor* cause = causeForm ? causeForm->AsActor() : nullptr;
    if (!durationOverriden) {
      SpellHolds::Land(cause ? *cause : *this, *this, *kind,
                       static_cast<float>(effect.duration), effect.effectId,
                       effect.effectId);
    }
    return;
  }

  const espm::ActorValue av = data.primaryAV;
  const espm::MGEF::EffectType type = data.effectType;
  spdlog::trace("Actor value in ApplyMagicEffect(): {}",
                static_cast<std::underlying_type_t<espm::ActorValue>>(av));

  const bool isValue = av == espm::ActorValue::Health ||
    av == espm::ActorValue::Stamina || av == espm::ActorValue::Magicka;
  const bool isRate = av == espm::ActorValue::HealRate ||
    av == espm::ActorValue::StaminaRate || av == espm::ActorValue::MagickaRate;
  const bool isMult =
    av == espm::ActorValue::HealRateMult_or_CombatHealthRegenMultMod ||
    av == espm::ActorValue::StaminaRateMult ||
    av == espm::ActorValue::MagickaRateMult_or_CombatHealthRegenMultPowerMod;

  if (isValue) { // other types are unsupported
    /*
      THORNSWOOD PATCH (Thornswood #8378). A detrimental effect on health,
      stamina or magicka takes it away, as the game does (Damage Health is
      Restore Health's archetype and value with the Detrimental flag). Until
      eaten ingredients were applied nothing reached here with one, and this
      restored whatever came: Imp Stool or Nightshade would have healed.
    */
    const bool detrimental = data.IsFlagSet(espm::MGEF::Flags::Detrimental);
    if (detrimental && causeId) {
      // Thornswood #10494: a risen person's poison does nothing to undead.
      const auto causeForm = worldState->LookupFormByIdNoLoad(causeId);
      const MpActor* cause = causeForm ? causeForm->AsActor() : nullptr;
      if (cause && !cause->CanHarm(*this)) {
        return;
      }
    }
    float magnitude = effect.magnitude;
    if (hasSweetpie) {
      // this coefficient (workaround) has been added for sake of game
      // balance and because of disability to restrict players use potions
      // often on client side
      constexpr float kMagnitudeCoeff = 100.f;
      magnitude *= kMagnitudeCoeff;
    }
    /*
      THORNSWOOD PATCH (Thornswood #8391). The game applies a Value Modifier
      effect that has a duration, and no Recover flag, as its magnitude every
      second for that duration: Lingering Damage Health takes its magnitude
      each second, a food's Restore Health over time gives it each second.
      This applied the magnitude once, at once, whatever the duration. A
      reapplied effect (durationOverriden) is never one of these: only rate
      and multiplier effects are kept in activeMagicEffects.
    */
    const bool recover = data.IsFlagSet(espm::MGEF::Flags::Recover);
    const bool peak = type == espm::MGEF::EffectType::PeakValueMod;
    const bool overTime = (type == espm::MGEF::EffectType::ValueMod || peak) &&
      !recover && effect.duration > 0 && !durationOverriden;
    /*
      THORNSWOOD PATCH (Thornswood #8408). A Peak Value Modifier effect
      (Fortify Health, Ravage Health) moves the value's maximum, and the
      value with it, for its duration; an effect with the Recover flag gives
      back what it changed when it ends. Both landed here as a one-off
      restore or damage of their magnitude, so Fortify Health healed and
      Ravage Health hurt, and nothing came back at the end. With no duration
      such an effect is over as soon as it starts and changes nothing.
    */
    // Thornswood #10533. Without the Recover flag it gives nothing back and
    // moves the value every second, as a Value Modifier does (overTime):
    // Odin's Wizard Rend takes 25 magicka a second.
    const bool held = (peak && !overTime) || recover;
    if (held) {
      if (effect.duration > 0 && !durationOverriden) {
        const float delta = detrimental ? -magnitude : magnitude;
        StartHeldValueChange(av, peak ? delta : 0.f, delta, effect.duration,
                             data.IsFlagSet(espm::MGEF::Flags::NoDeathDispel),
                             effect.effectId, spellId);
      }
    } else if (overTime) {
      StartValueOverTime(av, magnitude, detrimental, effect.duration,
                         data.IsFlagSet(espm::MGEF::Flags::NoDeathDispel),
                         causeId, { spellId, effect.effectId });
    } else if (detrimental) {
      DamageActorValue(av, magnitude);
    } else {
      RestoreActorValuePatched(this, av, magnitude);
    }
  }

  /*
    THORNSWOOD PATCH (Thornswood #8416). A Value Modifier or Peak Value
    Modifier effect with a duration on any other value: a Resist Fire or
    Fortify One-Handed potion, a Weakness to Fire poison eaten. The game
    holds it on the value for the duration. Nothing here applied it, so on
    the server no such effect changed anything, and the server works out
    every hit (ActorCombatValues reads it now). A reapplied effect
    (durationOverriden) is never one of these: only rate and multiplier
    effects are kept in activeMagicEffects.
  */
  const bool otherValue =
    !isValue && !isRate && !isMult && av != espm::ActorValue::None;
  const bool modifies = type == espm::MGEF::EffectType::ValueMod ||
    type == espm::MGEF::EffectType::PeakValueMod;
  if (otherValue && modifies && effect.duration > 0 && !durationOverriden) {
    const float delta = data.IsFlagSet(espm::MGEF::Flags::Detrimental)
      ? -effect.magnitude
      : effect.magnitude;
    StartHeldValueChange(av, delta, delta, effect.duration,
                         data.IsFlagSet(espm::MGEF::Flags::NoDeathDispel),
                         effect.effectId, spellId);
  }

  if (isRate || isMult) {
    MpChangeForm changeForm = GetChangeForm();
    BaseActorValues baseValues = GetRecordValues();
    const ActiveMagicEffectsMap& activeEffects = changeForm.activeMagicEffects;
    const float baseValue = baseValues.GetValue(av);
    const uint32_t formId = GetFormId();
    auto now = std::chrono::system_clock::now();
    std::chrono::system_clock::time_point endTime;
    std::chrono::milliseconds duration;
    if (durationOverriden) {
      std::optional effect = GetChangeForm().activeMagicEffects.Get(av);
      if (!effect.has_value()) {
        spdlog::error(
          "MpActor with formId {:x} has no magic effect affecting "
          "actor value {}",
          GetFormId(),
          static_cast<std::underlying_type_t<espm::ActorValue>>(av));
        return;
      }
      endTime = effect.value().get().endTime;
      duration =
        std::chrono::duration_cast<std::chrono::milliseconds>(endTime - now);
    } else {
      endTime =
        now + Viet::TimeUtils::To<std::chrono::milliseconds>(effect.duration);
      duration =
        Viet::TimeUtils::To<std::chrono::milliseconds>(effect.duration);
    }
    uint32_t timerId;
    worldState->SetEffectTimer(duration, &timerId)
      .Then([formId, actorValue = av, worldState](Viet::Void) {
        auto& actor = worldState->GetFormAt<MpActor>(formId);
        actor.RemoveMagicEffect(actorValue);
      });

    ActiveMagicEffectsMap::Entry entry{ timerId, effect, endTime };
    if (activeEffects.Has(av)) {
      const ActiveMagicEffectsMap::Entry& entry =
        activeEffects.Get(av).value().get();
      worldState->RemoveEffectTimer(entry.timerId);
    }
    EditChangeForm([av, pEntry = &entry](MpChangeForm& changeForm) {
      changeForm.activeMagicEffects.Add(av, *pEntry);
    });
    pImpl->rateSources[av] = { spellId, effect.effectId };
    // Thornswood #10533. A harmful one lowers it, to nothing at most (Hush
    // stops magicka coming back); this raised it whatever the effect was.
    const bool lowers = data.IsFlagSet(espm::MGEF::Flags::Detrimental);
    if (isRate) {
      SetActorValue(av, lowers ? std::max(0.f, baseValue - effect.magnitude)
                               : effect.magnitude);
    } else {
      float mult = 1.f;
      if (lowers) {
        mult = std::max(0.f, MathUtils::PercentToMultNeg(effect.magnitude));
      } else if (type == espm::MGEF::EffectType::PeakValueMod) {
        mult = MathUtils::PercentToMultPos(effect.magnitude);
      } else if (type == espm::MGEF::EffectType::ValueMod) {
        mult = MathUtils::PercentToMultNeg(effect.magnitude);
      }
      if (MathUtils::IsNearlyEqual(1.f, mult)) {
        spdlog::error(
          "Unknown espm::MGEF::EffectType: {}",
          static_cast<std::underlying_type_t<espm::MGEF::EffectType>>(type));
      }
      spdlog::trace("Final multiplicator is {}", mult);
      // TODO: proper fix (or effects system) instead of monkey-patching 4x
      // higher mult
      // https://github.com/skyrim-multiplayer/skymp/pull/1852
      spdlog::trace("The result of baseValue * mult is: {}*{}={}", baseValue,
                    mult, baseValue * (mult * 4));
      SetActorValue(av, baseValue * (mult * 4));
    }
  }
}

void MpActor::ApplyMagicEffects(std::vector<espm::Effects::Effect>& effects,
                                bool hasSweetpie, bool durationOverriden)
{
  for (auto& effect : effects) {
    ApplyMagicEffect(effect, hasSweetpie, durationOverriden);
    // THORNSWOOD (Thornswood #8191). The effect's own scripts start once it
    // has landed. A reapplied effect (durationOverriden: the actor came
    // back with it still on) does not start them again.
    if (!durationOverriden && GetParent()) {
      GetParent()->GetMagicEffectScripts().OnEffectApplied(*this, this,
                                                           effect);
    }
  }
}

void MpActor::RemoveMagicEffect(const espm::ActorValue actorValue)
{
  pImpl->rateSources.erase(actorValue);
  try {
    const ActorValues baseActorValues = GetRecordValues();
    const float baseActorValue = baseActorValues.GetValue(actorValue);
    SetActorValue(actorValue, baseActorValue);
    EditChangeForm([actorValue](MpChangeForm& changeForm) {
      changeForm.activeMagicEffects.Remove(actorValue);
    });
  } catch (std::exception& e) {
    spdlog::error("MpActor::RemoveMagicEffect {:x} - {}", GetFormId(),
                  e.what());
  }
}

void MpActor::RemoveAllMagicEffects()
{
  pImpl->rateSources.clear();
  try {
    const ActorValues baseActorValues = GetRecordValues();
    SetActorValues(baseActorValues);
    EditChangeForm(
      [](MpChangeForm& changeForm) { changeForm.activeMagicEffects.Clear(); });
  } catch (std::exception& e) {
    spdlog::error("MpActor::RemoveAllMagicEffects {:x} - {}", GetFormId(),
                  e.what());
  }
}

void MpActor::ReapplyMagicEffects()
{
  // TODO: Implement range-based for loop for MagicEffectsMap
  std::vector<espm::Effects::Effect> activeEffects =
    GetChangeForm().activeMagicEffects.GetAllEffects();
  if (activeEffects.empty()) {
    return;
  }
  const auto& modFiles = GetParent()->espmFiles;
  const bool hasSweetpie = std::any_of(
    modFiles.begin(), modFiles.end(),
    [](std::string_view fileName) { return fileName == "SweetPie.esp"; });
  ApplyMagicEffects(activeEffects, hasSweetpie, true);
}

namespace {
uint64_t NextValueOverTimeId() noexcept
{
  static uint64_t next = 0;
  return ++next;
}
}

void MpActor::StartValueOverTime(espm::ActorValue av, float perSecond,
                                 bool detrimental, uint32_t seconds,
                                 bool noDeathDispel, uint32_t causeId,
                                 ActiveEffect source)
{
  WorldState* worldState = GetParent();
  if (!worldState || seconds == 0) {
    return;
  }
  const uint64_t id = NextValueOverTimeId();
  Impl::ValueOverTime entry;
  entry.av = av;
  entry.perSecond = std::abs(perSecond);
  entry.detrimental = detrimental;
  entry.noDeathDispel = noDeathDispel;
  entry.secondsLeft = seconds;
  entry.causeId = causeId;
  entry.source = source;

  pImpl->valuesOverTime[id] = entry;
  QueueValueOverTimeTick(id);
}

// One timer a second: each tick lands that second's magnitude and queues
// the next, so the whole effect lands over its duration and no more.
void MpActor::QueueValueOverTimeTick(uint64_t id)
{
  WorldState* worldState = GetParent();
  auto it = pImpl->valuesOverTime.find(id);
  if (!worldState || it == pImpl->valuesOverTime.end()) {
    return;
  }
  uint32_t timerId = 0;
  worldState->SetEffectTimer(std::chrono::seconds(1), &timerId)
    .Then([worldState, formId = GetFormId(), id](Viet::Void) {
      // A copy: the tick may end in the actor's removal (a death's events).
      const std::shared_ptr<MpForm> form =
        worldState->LookupFormByIdNoLoad(formId);
      if (auto actor = form ? form->AsActor() : nullptr) {
        actor->TickValueOverTime(id);
      }
    });
  it->second.timerId = timerId;
}

void MpActor::TickValueOverTime(uint64_t id)
{
  auto it = pImpl->valuesOverTime.find(id);
  if (it == pImpl->valuesOverTime.end()) {
    return; // Ended, or queued for an actor this one replaced.
  }
  Impl::ValueOverTime entry = it->second;
  pImpl->valuesOverTime.erase(it);
  entry.timerId.reset();
  --entry.secondsLeft;

  // An effect kept through death (No Death Dispel) does not move a dead
  // actor's values; it runs on and moves them again once it is alive.
  const uint64_t life = GetRuntimeLifeIdentity();
  if (!IsDead()) {
    if (entry.detrimental) {
      const std::shared_ptr<MpForm> cause = entry.causeId
        ? GetParent()->LookupFormByIdNoLoad(entry.causeId)
        : nullptr;
      DamageActorValue(entry.av, entry.perSecond,
                       cause ? cause->AsActor() : nullptr);
    } else {
      RestoreActorValue(entry.av, entry.perSecond);
    }
  }

  // The second's damage may have killed the actor, and the death ended the
  // effects it dispels; this one was out of the list while it landed, so it
  // is put back only if death would have kept it. A death's events may also
  // have given the actor a new life or a new change form, which end it.
  if (entry.secondsLeft == 0 || GetRuntimeLifeIdentity() != life ||
      (IsDead() && !entry.noDeathDispel)) {
    return;
  }
  pImpl->valuesOverTime[id] = entry;
  QueueValueOverTimeTick(id);
}

namespace {
float GetPercentage(const ActorValues& values, espm::ActorValue av)
{
  switch (av) {
    case espm::ActorValue::Health:
      return values.healthPercentage;
    case espm::ActorValue::Stamina:
      return values.staminaPercentage;
    case espm::ActorValue::Magicka:
      return values.magickaPercentage;
    default:
      throw std::invalid_argument("Not health, stamina or magicka");
  }
}

void SetPercentageOf(ActorValues& values, espm::ActorValue av, float value)
{
  value = std::min(value, 1.f);
  switch (av) {
    case espm::ActorValue::Health:
      values.healthPercentage = value;
      break;
    case espm::ActorValue::Stamina:
      values.staminaPercentage = value;
      break;
    case espm::ActorValue::Magicka:
      values.magickaPercentage = value;
      break;
    default:
      throw std::invalid_argument("Not health, stamina or magicka");
  }
}
}

namespace {
bool IsPoolValue(espm::ActorValue av)
{
  return av == espm::ActorValue::Health || av == espm::ActorValue::Stamina ||
    av == espm::ActorValue::Magicka;
}
}

void MpActor::StartHeldValueChange(espm::ActorValue av, float maxDelta,
                                   float currentDelta, uint32_t seconds,
                                   bool noDeathDispel, uint32_t effectId,
                                   uint32_t spellId)
{
  WorldState* worldState = GetParent();
  if (!worldState || seconds == 0 || IsDead()) {
    return;
  }
  if (!IsPoolValue(av)) {
    // Thornswood #8416. See the header: held as it is, nothing sent.
    for (auto it = pImpl->heldValueChanges.begin();
         it != pImpl->heldValueChanges.end();) {
      if (effectId != 0 && it->second.av == av &&
          it->second.effectId == effectId) {
        if (it->second.timerId) {
          worldState->RemoveEffectTimer(*it->second.timerId);
        }
        it = pImpl->heldValueChanges.erase(it);
      } else {
        ++it;
      }
    }
    const uint64_t id = NextValueOverTimeId();
    Impl::HeldValueChange entry;
    entry.av = av;
    entry.maxDelta = maxDelta;
    entry.currentDelta = currentDelta;
    entry.noDeathDispel = noDeathDispel;
    entry.effectId = effectId;
    entry.spellId = spellId;
    uint32_t timerId = 0;
    worldState->SetEffectTimer(std::chrono::seconds(seconds), &timerId)
      .Then([worldState, formId = GetFormId(), id](Viet::Void) {
        const std::shared_ptr<MpForm> form =
          worldState->LookupFormByIdNoLoad(formId);
        if (auto actor = form ? form->AsActor() : nullptr) {
          actor->EndHeldValueChange(id);
        }
      });
    entry.timerId = timerId;
    pImpl->heldValueChanges[id] = entry;
    return;
  }
  ActorValues values = GetChangeForm().actorValues;
  const float current =
    GetPercentage(values, av) * GetMaximumValues().GetValue(av);

  const uint64_t id = NextValueOverTimeId();
  Impl::HeldValueChange entry;
  entry.av = av;
  entry.maxDelta = maxDelta;
  entry.currentDelta = currentDelta;
  entry.noDeathDispel = noDeathDispel;
  entry.effectId = effectId;
  entry.spellId = spellId;
  uint32_t timerId = 0;
  worldState->SetEffectTimer(std::chrono::seconds(seconds), &timerId)
    .Then([worldState, formId = GetFormId(), id](Viet::Void) {
      // A copy: the end may end in the actor's removal (a death's events).
      const std::shared_ptr<MpForm> form =
        worldState->LookupFormByIdNoLoad(formId);
      if (auto actor = form ? form->AsActor() : nullptr) {
        actor->EndHeldValueChange(id);
      }
    });
  entry.timerId = timerId;
  pImpl->heldValueChanges[id] = entry;

  // The value moves with its maximum: what it lacks of the maximum (its
  // damage) is the same before and after.
  SetPercentageOf(values, av,
                  (current + currentDelta) / GetMaximumValues().GetValue(av));
  NetSetPercentages(values, nullptr, std::vector<espm::ActorValue>{ av });
}

void MpActor::EndHeldValueChangesLike(espm::ActorValue av, bool lowers,
                                      uint32_t effectId,
                                      const std::vector<uint32_t>& keywordIds)
{
  WorldState* worldState = GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return;
  }
  std::vector<uint64_t> alike;
  for (const auto& [id, held] : pImpl->heldValueChanges) {
    if (held.av != av || !held.effectId || (held.currentDelta < 0.f) != lowers) {
      continue;
    }
    const auto keywords =
      worldState->GetEspm().GetBrowser().LookupById(held.effectId)
        .GetGlobalKeywordIds(worldState->GetEspmCache());
    if (held.effectId == effectId ||
        std::any_of(keywords.begin(), keywords.end(), [&](uint32_t keyword) {
          return std::find(keywordIds.begin(), keywordIds.end(), keyword) !=
            keywordIds.end();
        })) {
      alike.push_back(id);
    }
  }
  for (const auto id : alike) {
    const auto it = pImpl->heldValueChanges.find(id);
    if (it != pImpl->heldValueChanges.end() && it->second.timerId) {
      worldState->RemoveEffectTimer(*it->second.timerId);
    }
    EndHeldValueChange(id);
  }
}

std::vector<MpActor::ActiveEffect> MpActor::GetActiveEffects() const
{
  std::vector<ActiveEffect> result;
  for (const auto& [id, held] : pImpl->heldValueChanges) {
    result.push_back({ held.spellId, held.effectId });
  }
  for (const auto& [id, overTime] : pImpl->valuesOverTime) {
    result.push_back(overTime.source);
  }
  for (const auto& [av, source] : pImpl->rateSources) {
    result.push_back(source);
  }
  for (const auto& hold : pImpl->spellHolds) {
    if (hold) {
      result.push_back({ hold->sourceId, hold->effectId });
    }
  }
  return result;
}

void MpActor::EndEffectsOfSpell(uint32_t spellId)
{
  WorldState* worldState = GetParent();
  if (!worldState) {
    return;
  }
  const auto ends = [spellId](uint32_t source) {
    return source != 0 && (spellId == 0 || source == spellId);
  };
  std::vector<uint64_t> held;
  for (const auto& [id, change] : pImpl->heldValueChanges) {
    if (ends(change.spellId)) {
      held.push_back(id);
    }
  }
  for (const auto id : held) {
    const auto it = pImpl->heldValueChanges.find(id);
    if (it != pImpl->heldValueChanges.end() && it->second.timerId) {
      worldState->RemoveEffectTimer(*it->second.timerId);
    }
    EndHeldValueChange(id);
  }
  std::erase_if(pImpl->valuesOverTime, [&](const auto& entry) {
    if (!ends(entry.second.source.spellId)) {
      return false;
    }
    if (entry.second.timerId) {
      worldState->RemoveEffectTimer(*entry.second.timerId);
    }
    return true;
  });
  std::vector<espm::ActorValue> rates;
  for (const auto& [av, source] : pImpl->rateSources) {
    if (ends(source.spellId)) {
      rates.push_back(av);
    }
  }
  for (const auto av : rates) {
    const auto changeForm = GetChangeForm();
    if (const auto entry = changeForm.activeMagicEffects.Get(av)) {
      worldState->RemoveEffectTimer(entry->get().timerId);
    }
    RemoveMagicEffect(av);
  }
  for (size_t kind = 0; kind < SpellHolds::kKinds; ++kind) {
    if (const auto& hold = pImpl->spellHolds[kind];
        hold && ends(hold->sourceId)) {
      EndSpellHold(static_cast<SpellHolds::Kind>(kind));
    }
  }
}

void MpActor::EndHeldValueChange(uint64_t id)
{
  auto it = pImpl->heldValueChanges.find(id);
  if (it == pImpl->heldValueChanges.end()) {
    return; // Ended, or queued for an actor this one replaced.
  }
  const Impl::HeldValueChange entry = it->second;
  if (!IsPoolValue(entry.av)) {
    pImpl->heldValueChanges.erase(it); // Thornswood #8416: nothing to send.
    return;
  }
  ActorValues values = GetChangeForm().actorValues;
  const float current =
    GetPercentage(values, entry.av) * GetMaximumValues().GetValue(entry.av);
  pImpl->heldValueChanges.erase(it);
  if (IsDead()) {
    return; // Kept through death (No Death Dispel): only its maximum goes.
  }
  SetPercentageOf(values, entry.av,
                  (current - entry.currentDelta) /
                    GetMaximumValues().GetValue(entry.av));
  NetSetPercentages(values, nullptr,
                    std::vector<espm::ActorValue>{ entry.av });
}

void MpActor::SetGamemodeValueAdds(std::map<espm::ActorValue, float> adds)
{
  pImpl->gamemodeValueAdds = std::move(adds);
}

const std::map<espm::ActorValue, float>& MpActor::GetGamemodeValueAdds() const
{
  return pImpl->gamemodeValueAdds;
}

void MpActor::ModActorValue(espm::ActorValue av, float delta)
{
  if (av == espm::ActorValue::None || !std::isfinite(delta) || delta == 0.f) {
    return;
  }
  const bool moves = IsPoolValue(av) && !IsDead();
  ActorValues values = GetChangeForm().actorValues;
  const float current =
    moves ? GetPercentage(values, av) * GetMaximumValues().GetValue(av) : 0.f;

  auto& mods = pImpl->scriptValueMods;
  auto& sum = mods[av];
  sum += delta;
  // What a script gives back is what it took, but for float rounding.
  if (std::abs(sum) < 0.0001f) {
    mods.erase(av);
  }
  if (GetUserId() != Networking::InvalidUserId) {
    SendToUser(CreatePropertyMessage_(this, "valueMods", GetValueModsDump()),
               true);
  }
  if (moves) {
    // As a held change does: the value moves with its maximum.
    SetPercentageOf(values, av,
                    (current + delta) / GetMaximumValues().GetValue(av));
    NetSetPercentages(values, nullptr, std::vector<espm::ActorValue>{ av });
  }
}

void MpActor::SetCriticalStage(int stage)
{
  constexpr int kDisintegrated = 4;
  SetPropertyValueDump(
    "criticalStage",
    stage > 0 && stage <= kDisintegrated ? std::to_string(stage) : "null",
    true, true);
}

void MpActor::AttachAshPile(uint32_t activatorId)
{
  auto worldState = GetParent();
  if (!worldState || !IsDead() || IsDisabled()) {
    spdlog::warn("MpActor::AttachAshPile {:x} - no body to stand for",
                 GetFormId());
    return;
  }
  if (FindAshPile()) {
    return;
  }
  const auto record =
    worldState->GetEspm().GetBrowser().LookupById(activatorId);
  if (!record.rec || record.rec->GetType() != espm::ACTI::kType) {
    spdlog::error("MpActor::AttachAshPile {:x} - {:x} is not an activator",
                  GetFormId(), activatorId);
    return;
  }
  auto pile = std::make_unique<MpObjectReference>(
    LocationalData{ GetPos(), { 0.f, 0.f, GetAngle().z }, GetCellOrWorld() },
    GetCallbacks(), activatorId, espm::ACTI::kType);
  const auto pileId = worldState->GenerateFormId();
  worldState->AddForm(std::move(pile), pileId);
  // Kept with the two of them: the body and its pile are both there after a
  // restart.
  auto& placed = worldState->GetFormAt<MpObjectReference>(pileId);
  placed.SetPropertyValueDump(kAshPileBodyProperty,
                              std::to_string(GetFormId()), false, false);
  SetPropertyValueDump(kAshPileProperty, std::to_string(pileId), false, false);
  placed.ForceSubscriptionsUpdate();
}

MpObjectReference* MpActor::FindAshPile() const
{
  const auto id = nlohmann::json::parse(
    GetDynamicFields().GetValueDump(kAshPileProperty), nullptr, false);
  if (!id.is_number_unsigned() || !GetParent()) {
    return nullptr;
  }
  const auto form = GetParent()->LookupFormById(id.get<uint32_t>());
  const auto pile = form ? form->AsObjectReference() : nullptr;
  return pile && !pile->IsDeleted() ? pile : nullptr;
}

void MpActor::RemoveAshPile()
{
  if (auto pile = FindAshPile()) {
    pile->Delete();
  }
  if (GetDynamicFields().GetValueDump(kAshPileProperty) != "null") {
    SetPropertyValueDump(kAshPileProperty, "null", false, false);
  }
}

bool MpActor::TakeSoul()
{
  if (pImpl->soulTaken) {
    return false;
  }
  pImpl->soulTaken = true;
  return true;
}

std::string MpActor::GetValueModsDump() const
{
  auto dump = nlohmann::json::array();
  for (const auto& [av, sum] : pImpl->scriptValueMods) {
    // Two values carry two names ("HealRateMult_or_..."): the first is the one
    // Papyrus takes.
    const auto name = ActorCombatValues::NameOf(av);
    dump.push_back({ std::string(name.substr(0, name.find("_or_"))), sum });
  }
  return dump.dump();
}

void MpActor::SetGamemodeHitMods(std::map<std::string, float> mods)
{
  pImpl->gamemodeHitMods = std::move(mods);
}

const std::map<std::string, float>& MpActor::GetGamemodeHitMods() const
{
  return pImpl->gamemodeHitMods;
}

void MpActor::SetLastBlockedHitAt(
  std::optional<std::chrono::system_clock::time_point> at)
{
  pImpl->lastBlockedHitAt = at;
}

std::optional<std::chrono::system_clock::time_point>
MpActor::GetLastBlockedHitAt() const
{
  return pImpl->lastBlockedHitAt;
}

float MpActor::GetHeldValueDelta(espm::ActorValue av) const
{
  if (IsPoolValue(av)) {
    return 0.f; // Those are on the value itself (GetMaximumValues).
  }
  float sum = 0.f;
  if (const auto it = pImpl->scriptValueMods.find(av);
      it != pImpl->scriptValueMods.end()) {
    sum += it->second; // Thornswood #9919
  }
  for (const auto& [id, held] : pImpl->heldValueChanges) {
    if (held.av == av) {
      sum += held.maxDelta;
    }
  }
  return sum;
}

float MpActor::GetHeldValueDeltaOf(espm::ActorValue av,
                                   uint32_t keywordId) const
{
  WorldState* worldState = GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return 0.f;
  }
  float sum = 0.f;
  for (const auto& [id, held] : pImpl->heldValueChanges) {
    if (held.av != av || !held.effectId) {
      continue;
    }
    const auto keywords = worldState->GetEspm()
                            .GetBrowser()
                            .LookupById(held.effectId)
                            .GetGlobalKeywordIds(worldState->GetEspmCache());
    if (std::find(keywords.begin(), keywords.end(), keywordId) !=
        keywords.end()) {
      sum += held.maxDelta;
    }
  }
  return sum;
}

void MpActor::EndValuesOverTime(bool death)
{
  WorldState* worldState = GetParent();
  for (auto it = pImpl->valuesOverTime.begin();
       it != pImpl->valuesOverTime.end();) {
    if (death && it->second.noDeathDispel) {
      ++it;
      continue;
    }
    if (worldState && it->second.timerId) {
      worldState->RemoveEffectTimer(*it->second.timerId);
    }
    it = pImpl->valuesOverTime.erase(it);
  }
  // Thornswood #8408. A held change ends with them, giving nothing back: a
  // dead actor's values are nothing, and a new change form or the actor's
  // removal replaces them.
  for (auto it = pImpl->heldValueChanges.begin();
       it != pImpl->heldValueChanges.end();) {
    if (death && it->second.noDeathDispel) {
      ++it;
      continue;
    }
    if (worldState && it->second.timerId) {
      worldState->RemoveEffectTimer(*it->second.timerId);
    }
    it = pImpl->heldValueChanges.erase(it);
  }
}

std::array<std::optional<Inventory::Entry>, 2> MpActor::GetEquippedWeapon()
  const
{
  std::array<std::optional<Inventory::Entry>, 2> wornEntries;
  // 0 -> left hand, 1 -> right hand
  auto& espmBrowser = GetParent()->GetEspm().GetBrowser();
  for (const auto& entry : GetEquipment().inv.entries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      espm::LookupResult res = espmBrowser.LookupById(entry.baseId);
      auto* record = espm::Convert<espm::WEAP>(res.rec);
      if (record) {
        if (entry.GetWorn() == Inventory::Worn::Left) {
          wornEntries[0] = std::move(entry);
        }
        if (entry.GetWorn() == Inventory::Worn::Right) {
          wornEntries[1] = std::move(entry);
        }
      }
    }
  }
  return wornEntries;
}

std::array<std::optional<Inventory::Entry>, 2> MpActor::GetEquippedScroll()
  const
{
  std::array<std::optional<Inventory::Entry>, 2> wornEntries;
  // 0 -> left hand, 1 -> right hand
  auto& espmBrowser = GetParent()->GetEspm().GetBrowser();
  for (const auto& entry : GetEquipment().inv.entries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      espm::LookupResult res = espmBrowser.LookupById(entry.baseId);
      auto* record = espm::Convert<espm::SCRL>(res.rec);
      if (record) {
        if (entry.GetWorn() == Inventory::Worn::Left) {
          wornEntries[0] = std::move(entry);
        }
        if (entry.GetWorn() == Inventory::Worn::Right) {
          wornEntries[1] = std::move(entry);
        }
      }
    }
  }
  return wornEntries;
}

bool MpActor::HoldsScroll(uint32_t scrollId) const
{
  const auto& held = pImpl->heldScrolls;
  return scrollId != 0 &&
    std::find(held.begin(), held.end(), scrollId) != held.end();
}

std::array<std::optional<Inventory::Entry>, 2> MpActor::GetEquippedLight()
  const
{
  std::array<std::optional<Inventory::Entry>, 2> wornEntries;
  // 0 -> left hand, 1 -> right hand
  auto& espmBrowser = GetParent()->GetEspm().GetBrowser();
  for (const auto& entry : GetEquipment().inv.entries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      espm::LookupResult res = espmBrowser.LookupById(entry.baseId);
      auto* record = espm::Convert<espm::LIGH>(res.rec);
      if (record) {
        if (entry.GetWorn() == Inventory::Worn::Left) {
          wornEntries[0] = std::move(entry);
        }
        if (entry.GetWorn() == Inventory::Worn::Right) {
          wornEntries[1] = std::move(entry);
        }
      }
    }
  }
  return wornEntries;
}

std::array<std::optional<Inventory::Entry>, 2> MpActor::GetEquippedShield()
  const
{
  std::array<std::optional<Inventory::Entry>, 2> wornEntries;
  // 0 -> left hand, 1 -> right hand
  auto& espmBrowser = GetParent()->GetEspm().GetBrowser();
  auto& espmCache = GetParent()->GetEspmCache();
  constexpr uint32_t kBodShield = 0x00000200;

  for (const auto& entry : GetEquipment().inv.entries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      espm::LookupResult res = espmBrowser.LookupById(entry.baseId);
      auto* record = espm::Convert<espm::ARMO>(res.rec);
      if (record) {
        auto data = record->GetData(espmCache);
        bool isShield = false;

        if (data.bod2.present) {
          isShield = (data.bod2.bodyPartFlags & kBodShield) != 0;
        } else if (data.bodt.present) {
          isShield = (data.bodt.bodyPartFlags & kBodShield) != 0;
        } else {
          continue;
        }

        if (!isShield) {
          continue;
        }

        // In Skyrim, in the equipment data, the shield has the worn flag and
        // not the wornLeft, although it is actually in the left hand.
        if (entry.GetWorn() == Inventory::Worn::Right) {
          wornEntries[0] = std::move(entry);
        }
      }
    }
  }
  return wornEntries;
}
