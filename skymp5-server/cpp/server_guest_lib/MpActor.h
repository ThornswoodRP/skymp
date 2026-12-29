#pragma once
#include "AnimationData.h"
#include "Appearance.h"
#include "Equipment.h"
#include "FallReports.h"
#include "GetBaseActorValues.h"
#include "MpObjectReference.h"
#include "SpellHolds.h"
#include "SpellWards.h"
#include "libespm/espm.h"
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "DeathStateContainerMessage.h"

class WorldState;
struct ActorValues;
class RespawnEvent;
class ActiveMagicEffectsMap;
struct SpellCastMessage;
struct UpdateMovementMessage;

class MpActor : public MpObjectReference
{
public:
  friend class RespawnEvent;

  static const char* Type() { return "Actor"; }
  const char* GetFormType() const override { return "Actor"; }

  MpActor(const LocationalData& locationalData_,
          const FormCallbacks& calbacks_, uint32_t optBaseId = 0);

  const bool& IsRaceMenuOpen() const;
  const bool& IsDead() const;
  const bool& IsRespawning() const;
  // Process-local lifetime/ownership fence. Never written into a change form.
  uint64_t GetRuntimeIdentity() const noexcept;
  uint64_t GetRuntimeLifeIdentity() const noexcept;
  void InvalidateRuntimeIdentity(bool preserveLife = false) noexcept;
  // Revoke NPC authority derived from this human's ending session.
  void ReleaseHostedActors() noexcept;
  // THORNSWOOD (Thornswood #6247). ReleaseHostedActors for a session that
  // ends while the world goes on (the person leaves, or their connection is
  // moved to another character): everybody near each NPC it held hears that
  // nobody hosts it, so one of them asks for it at once.
  void HandOffHostedActors();
  void AcceptClientHost();
  bool HasRuntimeIdentity(uint64_t expected) const;
  bool CompareAndSetActorProperty(int32_t expectedProfileId,
    const InventoryPropertyChange& property);
  bool CompareAndSetActorPropertyAndSpells(int32_t expectedProfileId,
    const InventoryPropertyChange& property,
    const std::vector<uint32_t>& expectedSpells,
    const std::vector<uint32_t>& replacementSpells, bool visibleByOwner);
  bool HasAuthoritativeSpellList() const;
  struct InventoryEquipmentChange
  {
    Inventory expectedInventory;
    Inventory replacementInventory;
    Equipment expectedEquipment;
    Equipment replacementEquipment;
    uint64_t expectedLifeGeneration;
    uint64_t expectedRuntimeIdentity;
  };
  bool CompareAndSetActorInventoryAndEquipment(int32_t expectedProfileId,
    const InventoryEquipmentChange& change);

  bool IsServerControlled() const
  {
    return GetDynamicFields().GetValueDump("_skympServerControlled") == "true";
  }
  void SetServerControlled(bool controlled);
  // Dungeon tiers 1 to 5 (Thornswood #8102); 0 is no tier.
  static constexpr int kMaxNpcDifficultyTier = 5;
  void SetNpcDifficultyTier(int tier);
  int GetNpcDifficultyTier() const;
  // The whole health of this NPC, from what its record gives it: its own
  // number where the combat stats hold one, or the record's times the tier's
  // multiplier and the stats'.
  float GetNpcHealthFrom(float recordHealth) const;
  float GetNpcDamageMultiplier() const;
  // THORNSWOOD (the Server Mechanics package's dungeon combat stats, for the
  // dungeon port of Thornswood #9179). A spawn's own health and damage, as
  // multipliers over its record and on top of its tier:
  // {"healthMultiplier": 0.1..100, "damageMultiplier": 0.1..100}, or null to
  // take them off. Server owned NPCs only, as the tier. "health" (1..100000)
  // in place of healthMultiplier is the whole health itself, whatever the
  // record and the tier say (Thornswood #8615): a leveled list draws bases of
  // 50 to 710 health for one spot, and no one multiplier makes those even.
  static constexpr float kMinNpcCombatMultiplier = 0.1f;
  static constexpr float kMaxNpcCombatMultiplier = 100.f;
  static constexpr float kMinNpcOwnHealth = 1.f;
  static constexpr float kMaxNpcOwnHealth = 100000.f;
  void SetNpcCombatStats(const nlohmann::json& stats);
  std::optional<float> GetNpcOwnHealth() const;
  std::pair<float, float> GetNpcCombatStats() const;
  // Thornswood #10494. A person who died and rose again: until it is taken
  // off, the actor counts as undead wherever the server asks for the game's
  // ActorTypeUndead keyword (PerkEntryPoints.cpp, ActorKeywords), and nothing
  // it does harms an actor that is undead (CanHarm): not a blow, a spell, a
  // poison, nor an explosion it set off. What restores health takes that much
  // from it (RestoreActorValue), and its own healing spells give nothing
  // (ActionListener.cpp). The game has no undead race a person
  // could be turned into and back without losing how they look. Kept with
  // the actor, so a restart leaves it on.
  void SetRisen(bool risen);
  bool IsRisen() const;
  bool CanHarm(const MpActor& target) const;
  // Thornswood #7312. How fast this NPC walks and runs: the forward walk and
  // forward run of its race's movement types (RACE WKMV and RNMV), or of the
  // Default Object Manager's (DOBJ DMWL and DMRN) where the race names none,
  // as the game picks them. Throws when the plugins do not say.
  struct ServerMovementSpeeds
  {
    float walk = 0.f;
    float run = 0.f;
  };
  ServerMovementSpeeds GetServerMovementSpeeds() const;
  // A speed above the NPC's walk is a run, and every game plays it as one.
  // No faster than its run.
  // direction is the way it moves, in degrees from the way it faces
  // (Thornswood #10552): 180 steps back from the one it watches.
  void UpdateServerMovement(const NiPoint3& pos, const NiPoint3& angle,
                            float speed, float direction = 0.f);
  void StopServerMovement();
  UpdateMovementMessage GetServerMovementMessage() const;
  // Thornswood #9920. Who this actor is in a fight with: the one it last
  // fought or was struck by, for 30 seconds. A person has one as an NPC does;
  // only an NPC the server runs acts on it (GetServerCombatTarget).
  uint32_t GetFightTarget() const;
  uint32_t GetServerCombatTarget() const;
  // Thornswood #10552. How long ago that blow was, 0 when none is remembered.
  std::chrono::milliseconds GetServerCombatTargetAge() const;
  void RecordServerCombatTarget(uint32_t targetId);
  // Thornswood #10588. Actor.StopCombat: it fights nobody, until somebody
  // strikes it or it finds a reason again.
  void ForgetServerCombatTarget();
  // Thornswood #6720. Draws a server NPC's weapon in every game, ahead of
  // its first swing, and keeps when that was sent.
  void DrawServerWeapon(std::chrono::steady_clock::time_point at =
                          std::chrono::steady_clock::now());
  std::chrono::steady_clock::time_point GetServerWeaponDrawnAt() const;
  // Thornswood #7312. Puts a server NPC's weapon away in every game, when
  // its fight is over. Nothing when it is already away.
  void SheatheServerWeapon();
  void PublishServerAttackAnimation(const AnimationData& animation);
  // Thornswood #10552. Raises or lowers a server NPC's shield in every game.
  // While it is up a blow from the front is blocked, as a person's block is
  // (SetIsBlockActive). Whether the shield is up afterwards: none goes up
  // without a shield worn and the weapon drawn, nor in a stagger. A swing or
  // a power attack, a stagger, death and putting the weapon away lower it.
  bool SetServerBlocking(bool up);
  bool StaggerServerNpc();
  bool IsServerNpcStaggered() const;
  // THORNSWOOD (Thornswood #10534). What a spell holds this actor in. Called
  // by SpellHolds::Land, which asks the gamemode first. One of a kind takes
  // the last one's place, and so does a mood another mood's. A freeze or a
  // mood breaks the swing the actor has begun.
  // sourceId and effectId: SpellHolds::Hold's.
  void HoldBySpell(SpellHolds::Kind kind, uint32_t causerId,
                   std::chrono::milliseconds time, uint32_t sourceId = 0,
                   uint32_t effectId = 0);
  std::optional<SpellHolds::Hold> GetSpellHold(SpellHolds::Kind kind) const;
  // The one SpellHolds::IsMood names that holds it.
  std::optional<SpellHolds::Hold> GetMood() const;
  bool IsFrozen() const;
  // Thornswood #10588. Can't take a step, and may still strike and cast.
  bool IsRooted() const;
  // Thornswood #10550. Nobody further off than a few steps sees them.
  bool IsInvisible() const;
  void EndSpellHold(SpellHolds::Kind kind);
  // Thornswood #8986. A server NPC's swing: begun now and over at end, on
  // the world's timer clock, its blows landing at their hit frames on
  // timers. A later swing, a stagger or a spell that holds it (HoldBySpell)
  // ends it, and so does death or being
  // disabled, so a blow still waiting for its hit frame does not land.
  // firstHit is when its first blow lands (Thornswood #10552).
  uint64_t BeginServerSwing(std::chrono::system_clock::time_point end,
                            std::chrono::system_clock::time_point firstHit);
  bool IsServerSwingCurrent(uint64_t swing) const;
  std::chrono::system_clock::time_point GetServerSwingEnd() const;
  std::chrono::system_clock::time_point GetServerSwingFirstHit() const;
  // Thornswood #10192. The arrows a server NPC has in the air: noted as each
  // leaves the bow, with the weapon it left and when it is gone for good.
  // TakeServerShot uses one up, when a hit with that weapon is reported, and
  // says whether there was one, so an arrow hits once and never without
  // having been shot.
  void NoteServerShot(uint32_t weaponId,
                      std::chrono::system_clock::time_point until);
  bool TakeServerShot(uint32_t weaponId);
  // THORNSWOOD (Thornswood #10536). The spell a server NPC is casting: begun
  // with its swing (BeginServerSwing), and done as it lets a spell fly, or
  // ended by EndServerCast, which stops it in every game. What breaks a
  // swing ends the cast too, and so do death and putting the weapon away.
  struct ServerCast
  {
    uint64_t swing = 0;
    size_t hand = 0;
    uint32_t spellId = 0;
    // What the NPC's graph plays when it lets go.
    const char* stopEvent = "";
    bool isStreaming = false;
  };
  void SetServerCast(const std::optional<ServerCast>& cast);
  // The cast of that swing, or any when it is 0. Whether there was one.
  bool EndServerCast(uint64_t swing = 0);
  // Every game near plays the cast on its copy of this NPC.
  void PublishServerCast(const SpellCastMessage& cast);
  // Thornswood #9034. Plays an animation event on a server NPC in every
  // game: an idle, or a furniture's enter and exit (IdleChairFrontEnter,
  // IdleChairFrontExit). A later observer gets it with the NPC. Only for a
  // living, enabled server NPC standing still with its weapon away.
  void PlayServerIdle(const std::string& animEventName);

  bool IsSpellLearned(uint32_t spellId) const; // including from base
  bool IsSpellLearnedFromBase(uint32_t spellId) const;
  // THORNSWOOD (#1688). Whether an entry of type `spellType` on the base
  // record `baseId` is one an actor on that base holds from the start. True
  // for every base but the Player record (0x7), which every person is created
  // on: from that record a person keeps only its abilities, never the
  // starting spells a new game hands the player (Flames and Healing).
  static bool InheritsBaseSpell(uint32_t baseId,
                                espm::SPEL::SpellType spellType);
  std::vector<uint32_t> GetSpellList() const;
  // THORNSWOOD (#6622). Pickpocketing is between people only (Patrick,
  // 26 Nov 2026). Whether `thief` may open `mark`'s pack in Skyrim's steal
  // window: two different people, both alive and in the world, the thief
  // sneaking and within kPickpocketReach of the mark in the same cell or
  // world. An NPC is never a mark and never a thief.
  static constexpr float kPickpocketReach = 256.f;
  static bool MayPickpocket(const MpActor& thief, const MpActor& mark);
  // THORNSWOOD (Thornswood #9546). Patrick, 20 Dec 2026: "Anyone can open
  // their pack" when a person is down. True while the gamemode's
  // thornswoodDown record on this actor says down (injury-and-disease.ts,
  // goDown and standUp write it).
  bool IsHeldDown() const;
  // Whether `taker` may open `mark`'s pack because the mark is down: two
  // different people, the taker alive and in the world, the mark held down,
  // within kPickpocketReach in the same cell or world. No sneak and no rob
  // unlock: anybody may.
  static bool MaySearchDowned(const MpActor& taker, const MpActor& mark);
  // MayPickpocket or MaySearchDowned: whether `taker` may open or take from
  // `mark`'s pack at all.
  static bool MayOpenPack(const MpActor& taker, const MpActor& mark);
  bool HasSkillUnlock(const char* name) const;
  // THORNSWOOD (Thornswood #9823). Light Fingers, "take a worn ring or
  // necklace": whether `thief`, who may pickpocket `mark` and holds the perk
  // (HitMods::kPickpocketWornJewellery), may take one `baseId` although the
  // mark wears it. A ring or a necklace is told by its keywords, and by the
  // same two the perk in Thornswood-Content.esp shows it by in the steal
  // window: VendorItemJewelry and not ClothingCirclet. Most amulets of the
  // Divines have no ClothingNecklace, so that one would leave them out, and
  // this leaves out the Daedric rings, which carry neither.
  static bool MayTakeWorn(const MpActor& thief, const MpActor& mark,
                          uint32_t baseId, uint32_t count);
  // How many of `baseId` this actor carries and does not wear: what a
  // pickpocket can take. A worn piece stays on its wearer. In 64 bits, as
  // Inventory::GetItemCount is (Thornswood #8355).
  uint64_t GetUnwornCount(uint32_t baseId) const;

  std::unique_ptr<const Appearance> GetAppearance() const;
  const std::string& GetAppearanceAsJson();
  bool HasStoredAppearance() const;
  bool ShouldPublishToOtherClients() const;
  bool ShouldPublishToOtherClients(bool hasAppearance) const;
  std::string GetLastAnimEventAsJson() const;
  const Equipment& GetEquipment() const;
  std::array<std::optional<Inventory::Entry>, 2> GetEquippedWeapon() const;
  std::array<std::optional<Inventory::Entry>, 2> GetEquippedScroll() const;
  // THORNSWOOD (Thornswood #10537). Whether a hand holds this scroll, or held
  // it last and has taken up nothing since. The game uses a scroll up as it
  // casts it, so the last one of a kind is out of the hand by the time the
  // cast is told of, and whether it is still owed is the pack's to say.
  [[nodiscard]] bool HoldsScroll(uint32_t scrollId) const;
  std::array<std::optional<Inventory::Entry>, 2> GetEquippedLight() const;
  std::array<std::optional<Inventory::Entry>, 2> GetEquippedShield() const;
  uint32_t GetRaceId() const;
  bool IsWeaponDrawn() const;
  espm::ObjectBounds GetBounds() const;
  const std::vector<FormDesc>& GetTemplateChain() const;
  // THORNSWOOD (Thornswood #9889). The NPC of a leveled base another actor
  // of that base became, for a copy of it. Before the actor joins a world:
  // what it wears and its values are read through the chain as it joins.
  void SetTemplateChain(const std::vector<FormDesc>& templateChain);
  // THORNSWOOD (Thornswood #9920). Makes this actor a copy of a person: their
  // face, name and what they wear, which nobody can take off it. Its own base
  // is an NPC's (kPersonCopyBase), since the person's says it is somebody's
  // character, and its values are a person's. Before the actor joins a world.
  void CopyPerson(const MpActor& person);
  // The form id of the person this actor is a copy of, or 0.
  uint32_t GetCopiedPerson() const;
  // Skyrim.esm DB02PlayerFriend: a person of the starting skills who wears,
  // carries and does nothing of their own.
  static constexpr uint32_t kPersonCopyBase = 0x2001f;
  bool IsCreatedAsPlayer() const;
  const ActorValues& GetActorValues() const;
  const ActiveMagicEffectsMap& GetActiveMagicEffects() const;
  int32_t GetProfileId() const;

  float GetHealthRespawnPercentage() const;
  float GetMagickaRespawnPercentage() const;
  float GetStaminaRespawnPercentage() const;

  bool ShouldSkipRestoration(
    espm::ActorValue av = espm::ActorValue::Health) const noexcept;
  void UpdateNextRestorationTime(espm::ActorValue av,
                                 std::chrono::seconds duration) noexcept;
  void BeginSelfHealing(size_t hand, uint32_t spell, float healthPerSecond,
                        float magickaPerSecond,
                        std::chrono::system_clock::time_point now);
  void EndSelfHealing(size_t hand, uint32_t spell,
                      std::chrono::system_clock::time_point now);
  float ReconcileSelfHealing(float requested, float naturallyAllowed,
                             std::optional<float> magicka,
                             std::chrono::system_clock::time_point now);

  void StartBoundWeapon(size_t hand, uint32_t formId,
                        std::chrono::system_clock::time_point until);
  [[nodiscard]] bool MatchesBoundWeapon(
    const Inventory::Entry& entry,
    std::chrono::system_clock::time_point now) const;
  void ReadBoundWeaponEquipment(const Inventory& equipment,
                               std::chrono::system_clock::time_point now);
  [[nodiscard]] bool HasActiveBoundWeapon(
    uint32_t formId, std::chrono::system_clock::time_point now) const;

  // THORNSWOOD (Thornswood #9672). A spell's effect gives its caster a perk
  // while it lasts (MGEF DATA's perk to apply), as Odin's Ondusi's Opening
  // and Unhinging do: their perk's Activate entry opens a lock. The server
  // keeps which until when, from the cast it checked (ActionListener::
  // OnSpellCast), and MpObjectReference::OpenLock asks it.
  void GiveSpellPerk(uint32_t perkId,
                     std::chrono::system_clock::time_point until);
  [[nodiscard]] std::vector<uint32_t> GetSpellPerks(
    std::chrono::system_clock::time_point now) const;

  // THORNSWOOD (Thornswood #9889). A spell this actor cast, checked by the
  // server (ActionListener::OnSpellCast), whose effects the server starts on
  // whoever it hits. A hit is the client's word; TakeSpellLanding holds it to
  // a cast: each cast lands once on an actor, the oldest first, and gives how
  // many times their usual time its effects hold. A cast lands until
  // flightEnds, when its projectile has flown its whole range, or until the
  // spell is cast again when that is later. Nothing: no cast of the spell is
  // left that has not landed on that actor.
  void RecordSpellInFlight(
    uint32_t spellId, float durationMult,
    std::chrono::system_clock::time_point flightEnds,
    std::chrono::system_clock::time_point now);
  // THORNSWOOD (Thornswood #9919). A stream (a concentration spell) lands on
  // whoever it hits for as long as the hand that casts it holds it, and for
  // as long again as its projectile flies.
  // Thornswood #10532: its answer is the new stream's own id, or nothing when
  // that hand is streaming the spell already (the game repeats the event).
  std::optional<uint64_t> BeginSpellStream(size_t hand, uint32_t spellId,
                                           float durationMult,
                                           std::chrono::milliseconds flight);
  void EndSpellStream(size_t hand,
                             std::chrono::system_clock::time_point now);
  // Thornswood #10579. The stream that hand holds comes from this staff, whose
  // charge pays for it from now on. GetSpellStreamStaff is that staff while
  // the stream is held, 0 for any other stream, and TakeSpellStreamSeconds how
  // long it has been held since it was last asked. Only WeaponCharge uses
  // them.
  void CountSpellStream(size_t hand, uint32_t staffId,
                        std::chrono::system_clock::time_point now);
  [[nodiscard]] uint32_t GetSpellStreamStaff(size_t hand) const;
  float TakeSpellStreamSeconds(size_t hand,
                               std::chrono::system_clock::time_point now);
  [[nodiscard]] bool IsStreamingSpell(size_t hand, uint32_t spellId) const;
  [[nodiscard]] bool IsSpellStreaming(size_t hand, uint64_t streamId) const;
  // Thornswood #10535. Only SpellWards reads or writes it.
  SpellWards::State& EditSpellWards();
  // Thornswood #10537. Whether TakeSpellLanding would find a cast.
  [[nodiscard]] bool HasSpellLanding(
    uint32_t spellId, uint32_t targetId,
    std::chrono::system_clock::time_point now) const;
  [[nodiscard]] std::optional<float> TakeSpellLanding(
    uint32_t spellId, uint32_t targetId,
    std::chrono::system_clock::time_point now);

  // THORNSWOOD (Thornswood #9889). Actor.SetGhost: nothing hurts a ghost,
  // and it can hurt others. It lasts as long as this actor is in the world's
  // memory, as the effect that makes one does.
  void SetGhost(bool ghost);
  [[nodiscard]] bool IsGhost() const noexcept;

  void SetRaceMenuOpen(bool isOpen);
  void SetAppearance(const Appearance* newAppearance);
  void SetEquipment(const Equipment& newEquipment);
  // Thornswood #10547. Its own game is told again what it may cast in.
  void SendSpellcastingRobes();
  // THORNSWOOD (Thornswood #10528, #10529). Changes the weapon in that hand
  // (0 left, 1 right), in the pack and in what the person wears. The rest of
  // its stack is left as it is, and nobody is told. False when the pack has no
  // such weapon.
  bool EditHeldWeapon(size_t hand,
                      const std::function<void(Inventory::Entry&)>& change);

  void SetHealthRespawnPercentage(float percentage);
  void SetMagickaRespawnPercentage(float percentage);
  void SetStaminaRespawnPercentage(float percentage);

  void AddToFaction(Faction faction, bool lazyLoad = true);
  bool IsInFaction(FormDesc factionForm, bool lazyLoad = true);
  // THORNSWOOD (Thornswood #8190). How this actor's factions take the other's,
  // by their records alone: 0 Neutral, 1 Enemy, 2 Ally, 3 Friend. Where they
  // disagree an ally counts before a friend and either before an enemy, as
  // NPC combat has it.
  int32_t GetFactionReaction(MpActor& other);
  std::vector<Faction> GetFactions(int minFactionID, int maxFactionID,
                                   bool lazyLoad = true);
  void RemoveFromFaction(FormDesc factionForm, bool lazyLoad = true);

  void VisitProperties(CreateActorMessage& message,
                       VisitPropertiesMode mode) override;
  void Disable() override;

  void SendToUser(const IMessageBase& message, bool reliable);
  void SendToUserDeferred(const IMessageBase& message, bool reliable,
                          int deferredChannelId,
                          bool overwritePreviousChannelMessages);

  Networking::UserId GetUserId() const;

  // Returns the actor to send messages to, considering hosters.
  // If this actor is offline and has a hoster, returns the hoster.
  // Otherwise returns this actor.
  MpActor& GetActorToSendTo();

  [[nodiscard]] bool OnEquip(uint32_t baseId);

  // Thornswood #1649. OnEquip of a base id no plugin has: a brewed bottle
  // the pack holds by its contents (Inventory::Made). Drinks it, or for a
  // poison only spends it, and takes one out of the pack.
  [[nodiscard]] bool OnEquipMade(uint32_t baseId);

  // TODO: consider removing the entire DestroyEventSink feature because it's
  // only used in unit tests
  class DestroyEventSink
  {
  public:
    virtual ~DestroyEventSink() = default;
    virtual void BeforeDestroy(MpActor& actor) = 0;
  };

  void AddEventSink(std::shared_ptr<DestroyEventSink> sink);
  void RemoveEventSink(std::shared_ptr<DestroyEventSink> sink);

  class DisableEventSink
  {
  public:
    virtual ~DisableEventSink() = default;
    virtual void BeforeDisable(MpActor& actor) = 0;
  };

  void AddEventSink(std::shared_ptr<DisableEventSink> sink);
  void RemoveEventSink(std::shared_ptr<DisableEventSink> sink);

  MpChangeForm GetChangeForm() const override;
  void ApplyChangeForm(const MpChangeForm& changeForm) override;

  uint32_t NextSnippetIndex(
    std::optional<Viet::Promise<VarValue>> promise = std::nullopt);

  void ResolveSnippet(uint32_t snippetIdx, VarValue v);
  // SetPercentages kills on a health of nothing without asking the gamemode;
  // NetSetPercentages asks first (Thornswood #1626). SetPercentage asks.
  void SetPercentages(const ActorValues& actorValues,
                      MpActor* aggressor = nullptr);
  void SetPercentage(espm::ActorValue av, float percentage);

  // The two sides of one fall, in either order (Thornswood #8899).
  void ReportFall(uint32_t seq, uint32_t teleportSeq,
                  std::optional<FallReports::Landing> landing,
                  std::optional<float> health);
  void ResyncFallHealth(uint32_t teleportSeq);
  void ConfirmOwnerHealth() noexcept;
  FallReports::FollowUp TakeFallFollowUp(uint32_t seq) noexcept;
  // Runtime-only server authority. A new actor lifetime revokes protection;
  // enabling it on a dead actor is an error, never a resurrection.
  bool IsGodMode() const noexcept;
  void SetGodMode(bool value);
  void NetSendChangeValues(
    const ActorValues& actorValues,
    const std::optional<std::vector<espm::ActorValue>>& avFilter);
  void NetSetPercentages(
    const ActorValues& actorValues, MpActor* aggressor,
    const std::optional<std::vector<espm::ActorValue>>& avFilter);

  std::chrono::steady_clock::time_point GetLastAttributesPercentagesUpdate();
  // Thornswood #8647. A weapon hit is remembered with the hand that struck
  // it (0 left, 1 right). With no hand given, the latest hit by either hand.
  std::chrono::steady_clock::time_point GetLastHitTime(
    std::optional<uint32_t> targetId,
    std::optional<size_t> hand = std::nullopt) const;
  size_t CountRecentHits(std::chrono::duration<float> timeWindow,
                         std::optional<size_t> hand = std::nullopt) const;

  void SetLastAttributesPercentagesUpdate(
    std::chrono::steady_clock::time_point timePoint =
      std::chrono::steady_clock::now());
  void SetLastHitTime(uint32_t targetId,
                      std::chrono::steady_clock::time_point timePoint,
                      size_t hand = 1);

  std::chrono::duration<float> GetDurationOfAttributesPercentagesUpdate(
    std::chrono::steady_clock::time_point now);

  void Kill(MpActor* killer = nullptr, bool shouldTeleport = false);

  // Thornswood #4507. The killmove one melee hit asks for, held only while
  // that hit's write runs (ActionListener::OnWeaponHit, KillMoveScope), so
  // only the death that write causes, by that killer, plays it
  // (NetSetPercentages, SendPendingKillMove).
  void SetPendingKillMove(uint32_t killerId, uint32_t idleId);
  void ClearPendingKillMove();
  void Respawn(bool shouldTeleport = true);
  void RespawnWithDelay(bool shouldTeleport = true);
  void Teleport(const LocationalData& position);
  // A bounded translation on the same exterior world does not reload the player.
  void CarryWithFerry(const NiPoint3& position);
  // THORNSWOOD (Thornswood #9823). Stops a character whose owner has left in
  // the middle of a fight: every game near them draws the last move it heard,
  // so a character left running would run on the spot, and one left blocking
  // would block for as long as it stood there.
  void StandStill();
  // THORNSWOOD (Thornswood #9823). The stamina points this actor had when its
  // latest swing began, which is what a swing is judged by: the points a
  // power attack takes are gone by the time it lands. What it has now when no
  // swing of its own was heard of.
  void RememberSwing();
  float GetStaminaAtSwing() const;

  // THORNSWOOD #1932. Each teleport the server tells this actor's own client
  // to carry out gets a number, and the client echoes the newest number it
  // has carried out in every movement packet
  // (UpdateMovementMessage::Data::teleportSeq). Without it the server cannot
  // tell a packet sent before the client moved from one sent after. Measured
  // on dev on 5 Oct 2026: the server stalled for 48 s, a held door activation
  // then moved the server's copy outside the Bannered Mare, and each of the
  // 232 movement packets the client had sent from inside during the stall
  // was answered with its own TeleportMessage2. Returns std::nullopt when no
  // user is attached, because the message then goes to a hoster, which does
  // not echo it.
  std::optional<uint32_t> NumberTeleportForOwnClient();

  // True for a movement packet the client sent before carrying out the
  // newest numbered teleport. It describes the place the client was told to
  // leave, so it is neither applied, passed on, nor answered with another
  // teleport. A packet without the echo is never judged here.
  bool IsSentBeforeNewestTeleport(std::optional<uint32_t> carriedOut) const;

  // A newly attached client has carried out none of the numbers given so
  // far, so nothing is outstanding for it.
  void ForgetTeleportsForOwnClient();

  // THORNSWOOD (Thornswood #6247). Moves are sent when they change, not on a
  // timer (UpdateMovementMessage::Data::moveSeq). True for a move numbered at
  // or below the last one this actor took from the same connection: it was
  // overtaken on the way and describes an older place. A move without a
  // number, or from another connection than the last, is always taken.
  // Taking a move remembers its number and its connection.
  bool TakeClientMove(Networking::UserId userId,
                      std::optional<uint32_t> moveSeq);
  // A new connection or hoster counts from 1 again.
  void ForgetClientMoves();
  // The number the server puts on the next move it passes on for this
  // actor. It only ever grows while the actor exists, so a reader that keeps
  // the highest it took since the actor was created for it never needs
  // telling that the sender (the person, or the NPC's hoster) changed.
  uint32_t NumberRelayedMove();

  // THORNSWOOD (Thornswood #6247). Ends this NPC's hosting by whoever holds
  // it, as ReleaseHostedActors does for each NPC of a session that ends:
  // nothing it held is rearmed until a new host accepts authority.
  void MarkHostAuthorityReleased() noexcept;

  void SetSpawnPoint(const LocationalData& position);
  LocationalData GetSpawnPoint() const;
  LocationalData GetEditorLocationalData() const;
  const float GetRespawnTime() const;
  void SetRespawnTime(float time);

  void SetIsDead(bool isDead);

  void RestoreActorValue(espm::ActorValue av, float value);
  // aggressor: whose doing it is, who a death by it is put down to.
  void DamageActorValue(espm::ActorValue av, float value,
                        MpActor* aggressor = nullptr);
  void SetActorValue(espm::ActorValue actorValue, float value);

  // TODO: only used in legacy MGEF implementation, remove when MGEF is
  // rewritten
  void SetActorValues(const ActorValues& actorValues);

  // What this actor's records and race give it, before what staff set for it.
  BaseActorValues GetRecordValues() const;
  BaseActorValues GetBaseValues() const;
  void RefreshPlayerBase();
  void RefreshPlayerBase(const BaseActorValues& base);
  BaseActorValues GetMaximumValues() const;

  // THORNSWOOD (Thornswood #8348). Says whether the item left the pack:
  // false when it was refused, a throw when the engine refused it with an
  // error. ActionListener answers the dropper (AnswerMove).
  bool DropItem(const uint32_t baseId, const Inventory::Entry& entry);

  // THORNSWOOD (Thornswood #8993). An arrow of this ammo left the bow and is
  // in the air. Bow shots and landings are counted per ammo, so a landing is
  // placed only for an arrow that was really shot.
  void NoteArrowShot(uint32_t ammoId);

  // THORNSWOOD (Thornswood #9823). How far the bow was drawn for each shot
  // that has not hit anybody yet: power as the shooter's game says it, 1 all
  // the way. TakeShotPower gives the one whose time in the air fits an arrow
  // that flew `distance` units at `speed` units a second times its power,
  // and forgets it. 1 when no such shot was told of.
  void NoteShotPower(uint32_t ammoId, float power,
                     std::chrono::steady_clock::time_point at);
  float TakeShotPower(uint32_t ammoId, float distance, float speed,
                      std::chrono::steady_clock::time_point now);
  // Puts the arrow down where the shooter's game says it came to rest, in
  // the shooter's own cell or world, as an item anybody can pick up; false
  // (with the reason in the log) when no arrow of that ammo is in the air.
  bool PlaceLandedArrow(uint32_t ammoId, const NiPoint3& pos,
                        const NiPoint3& rot);
  // How many arrows of this ammo are in the air.
  uint32_t ArrowsInFlight(uint32_t ammoId) const;
  void SetIsBlockActive(bool isBlockActive);
  bool IsBlockActive() const;
  // THORNSWOOD (decided by Patrick, 27 Dec 2026: a perfect block). Whether
  // the block is up and was raised within the last third of a second. A block
  // raised again within a second of the last one is an ordinary block, so
  // tapping the key does not make every block a perfect one.
  bool IsBlockJustRaised() const;
  static constexpr std::chrono::milliseconds kPerfectBlockWindow{ 333 };
  static constexpr std::chrono::milliseconds kPerfectBlockRest{ 1000 };
  NiPoint3 GetViewDirection() const;
  void IncreaseBlockCount() noexcept;
  void ResetBlockCount() noexcept;
  uint32_t GetBlockCount() const noexcept;
  void ApplyMagicEffect(espm::Effects::Effect& effect,
                        bool hasSweetpie = false,
                        bool durationOverriden = false, uint32_t causeId = 0,
                        uint32_t spellId = 0);
  void ApplyMagicEffects(std::vector<espm::Effects::Effect>& effects,
                         bool hasSweetpie = false,
                         bool durationOverriden = false);
  void RemoveMagicEffect(const espm::ActorValue actorValue);
  void RemoveAllMagicEffects();
  void ReapplyMagicEffects();

  // THORNSWOOD (Thornswood #10588). What is on this actor for a time: each
  // effect the server holds on its values, or holds it by (SpellHolds), and
  // the spell, scroll or enchantment that put it there, 0 for something
  // eaten, drunk or that a script did.
  struct ActiveEffect
  {
    uint32_t spellId = 0;
    uint32_t effectId = 0;
  };
  std::vector<ActiveEffect> GetActiveEffects() const;
  // Ends those of that spell before their time, or with 0 those of every
  // spell, giving back what they hold. What came from no spell stays.
  void EndEffectsOfSpell(uint32_t spellId);

  /*
    THORNSWOOD PATCH (Thornswood #8416). What the gamemode puts on the
    actor's values, by value, on top of everything the server reads itself
    (ActorCombatValues): Thornswood's skill tree, needs and injuries, the
    same totals its client sets in the game. The valueAdds property writes
    the whole of it at once. In memory only: the gamemode writes it again
    for each character it puts in the world, and a new change form clears
    it, as it ends the timed effects.
  */
  void SetGamemodeValueAdds(std::map<espm::ActorValue, float> adds);
  const std::map<espm::ActorValue, float>& GetGamemodeValueAdds() const;

  /*
    THORNSWOOD PATCH (Thornswood #9823). What the skill tree's perks do to a
    hit this actor deals or takes (HitMods.h): the hitMods property, written
    whole, in memory only like valueAdds. And when this actor last blocked a
    hit, by the world's timer clock, which Riposte reads on its next blow.
  */
  void SetGamemodeHitMods(std::map<std::string, float> mods);
  const std::map<std::string, float>& GetGamemodeHitMods() const;
  void SetLastBlockedHitAt(
    std::optional<std::chrono::system_clock::time_point> at);
  std::optional<std::chrono::system_clock::time_point> GetLastBlockedHitAt()
    const;

  // THORNSWOOD PATCH (Thornswood #8416). What the timed effects of eaten and
  // drunk items hold on a value other than health, stamina and magicka
  // (StartHeldValueChange): a Resist Fire potion's 40 on FireResist.
  float GetHeldValueDelta(espm::ActorValue av) const;
  // The part of it held by magic effects with this keyword.
  float GetHeldValueDeltaOf(espm::ActorValue av, uint32_t keywordId) const;

  // THORNSWOOD (Thornswood #10533). Ends what an effect of this kind holds on
  // the value, giving it back: one of the same magic effect, or one that
  // shares a keyword with it and moves the value the same way. A spell's
  // later effect takes the earlier one's place (SpellValues::Land).
  void EndHeldValueChangesLike(espm::ActorValue av, bool lowers,
                               uint32_t effectId,
                               const std::vector<uint32_t>& keywordIds);

  /*
    THORNSWOOD (Thornswood #9919). Actor.ModActorValue: a script adds to a
    value, and takes it off again when it is done (a frost spell's slow holds
    -50 on SpeedMult for its seconds). The sum by value is kept here, in
    memory like the effects whose scripts it comes from, and the server's own
    reads count it: ActorCombatValues, GetMaximumValues, and an NPC's walk
    and run. A person's own game moves them, so it is told the whole of it
    each time it changes and when it makes their character ("valueMods"), and
    puts the difference on them.
  */
  void ModActorValue(espm::ActorValue av, float delta);
  // [[name, sum], ...] in ActorValue's order: Skyrim looks at SpeedMult again
  // only when CarryWeight changes, so CarryWeight comes after it.
  std::string GetValueModsDump() const;

  // THORNSWOOD (Thornswood #9919). Actor.SetCriticalStage: how far the body
  // has come apart (0 not at all, 1 and 2 to goo, 3 and 4 to ash, begun and
  // done). Every game near shows it, and one that comes near later
  // ("criticalStage"). It ends when the actor stands up again.
  void SetCriticalStage(int stage);

  // THORNSWOOD (Thornswood #9919). Actor.AttachAshPile: a pile (an activator
  // record) where the dead actor lies, which stands for the body: a press on
  // it is a press on the body (MpObjectReference::Activate), whose pack
  // stays its own. One pile a death; it goes when the body does or stands up.
  void AttachAshPile(uint32_t activatorId);
  void RemoveAshPile();

  // Actor.TrapSoul takes a soul once a death. False: it is gone already.
  bool TakeSoul();

  bool GetConsoleCommandsAllowedFlag() const;
  void SetConsoleCommandsAllowedFlag(bool newValue);

  // Melee leaves out bows, crossbows and staves (Thornswood #10192).
  enum class WeaponChoice
  {
    Any,
    Melee
  };
  void EquipBestWeapon(WeaponChoice choice = WeaponChoice::Any);
  // The most damaging of its pack, and the best arrows or bolts there for a
  // bow or crossbow. An entry with a count of 0 when it carries none.
  Inventory::Entry FindBestWeapon(WeaponChoice choice) const;
  Inventory::Entry FindBestAmmo(uint32_t weaponId) const;

  // THORNSWOOD #1560. Replaces what this actor wears and tells everybody who
  // can see it. The change is counted here. See EquipmentBinding::Set.
  void ReplaceEquipment(Equipment newEquipment);

  // THORNSWOOD (Thornswood #1651). Gives the entries of this actor's
  // equipment record the names in `renamed`, when `renamed` is the record
  // with nothing but names changed: the same entries in the same order, the
  // same counts, extras, worn flags and spells. Returns false and changes
  // nothing otherwise. Nobody is told, because a name changes nothing anybody
  // sees on the actor. This is how the record follows the gamemode renaming
  // a piece in the pack; see EquipmentBinding::Set.
  bool RenameEquipment(const Equipment& renamed);

  // THORNSWOOD (Thornswood #6717). The record may name as worn only pieces
  // the pack holds, one unit of the pack for each worn entry, the way the
  // owner's client matches them at login (remoteServer.ts, applyPcInv). Drops
  // from `equipment` every worn entry whose base id `pack` no longer has a
  // unit left for, in the record's order, and counts the change. Returns
  // whether anything was dropped. The writes that take from an actor's pack
  // (MpObjectReference::SetInventory, CompareAndSetInventory, RemoveItems)
  // call it in the same edit that writes the pack, so the record never names
  // a piece the pack has lost. Entries not worn are left alone.
  static bool DropWornPiecesThePackLacks(Equipment& equipment,
                                         const Inventory& pack);

  // Sends this actor's equipment record to everybody who can see it, the
  // owner included, once each (Thornswood #6252).
  void PublishEquipment();

  void AddSpell(uint32_t spellId);

  // THORNSWOOD PATCH (Thornswood #4579). The magic effects disenchanting
  // taught this character, kept on its change form so they outlive the
  // session (MpChangeForm::learnedEnchantments).
  void LearnEnchantments(const std::vector<uint32_t>& effectIds);
  std::set<uint32_t> GetLearnedEnchantments() const;
  void RemoveSpell(uint32_t spellId);

  void SetLastAnimEvent(const std::optional<AnimationData>& animationData);
  std::optional<AnimationData> GetLastAnimEvent() const;

  // THORNSWOOD PATCH (Thornswood #3159). A bench's stock: the containers a
  // crafting bench may take materials from for this actor. Patrick, 22 Oct
  // 2026: a bench draws materials from chests you own in the same building.
  // Which chests those are is the gamemode's to say, and it says it when the
  // bench is pressed (CraftStockBinding, the craftStock property). The stock
  // opens when this actor takes that bench (MpObjectReference, FURN) and
  // closes when it leaves it, and it is never saved.
  //
  // While it is open, this actor's own client is sent its pack with the
  // stock's materials in it (GetInventoryWithBenchStock, MpObjectReference::
  // SendInventoryUpdate), because the game's crafting menu only lists what it
  // can make from the pack, and sent again when one of the containers
  // changes (MpObjectReference::SetBenchStockReader). Nothing moves until a
  // craft: CraftService takes what the pack lacks from the stock's
  // containers, in the same step that takes the rest from the pack
  // (CraftEvent::OnFireSuccess). The materials the client was shown and did
  // not use go when the bench closes, because the server's own inventory is
  // sent then.
  struct BenchStock
  {
    uint32_t workbenchId = 0;
    std::vector<uint32_t> containerIds;
    bool open = false;
  };

  // Names the stock for the next time this actor takes that bench, or none.
  // A stock that was open closes.
  void SetBenchStock(std::optional<BenchStock> stock);
  const std::optional<BenchStock>& GetBenchStock() const;

  // The actor took this bench: the stock named for it opens, and the client
  // is sent the pack with it at once, ahead of whatever is sent next, so the
  // crafting menu that opens next lists it. A stock named for another bench
  // is dropped. Returns true when a stock opened.
  bool OpenBenchStock(uint32_t workbenchId);

  // The actor left this bench: its stock closes, and the client is sent the
  // server's inventory. Another bench's stock is left alone.
  void CloseBenchStock(uint32_t workbenchId);

  // The containers of the stock open at this bench that still exist, in the
  // order the gamemode named them, or none.
  std::vector<MpObjectReference*> GetOpenBenchStock(uint32_t workbenchId);

  // What this actor's own client is shown as its pack: the inventory, and
  // while a stock is open, each of its containers' entries that carry
  // nothing but a base, a count and perhaps a name, the only kind a craft's
  // inputs take (Inventory::ResolveRemoval, Thornswood #3163). An entry that
  // would take a stack past what a count holds is left out rather than
  // thrown on.
  Inventory GetInventoryWithBenchStock();

private:
  void ApplyPercentages(const ActorValues& values, MpActor* aggressor,
                        bool sentHealth);
  void BreakServerSwing();

  struct Impl;
  std::shared_ptr<Impl> pImpl;
  bool factionsLoaded = false;

  bool SendAndSetDeathState(bool isDead, bool shouldTeleport);
  // Takes a server NPC's block down without telling anybody yet.
  void LowerServerShield();

  // THORNSWOOD PATCH (Thornswood #8391). A Value Modifier effect on health,
  // stamina or magicka with a duration changes the value by its magnitude
  // every second of that duration, as the game does, on the world's effect
  // timers. EndValuesOverTime ends the running ones: at death all but those
  // whose effect has the No Death Dispel flag, at a new change form all.
  // causeId: whose doing it is, who a death by it is put down to, or 0.
  void StartValueOverTime(espm::ActorValue av, float perSecond,
                          bool detrimental, uint32_t seconds,
                          bool noDeathDispel, uint32_t causeId,
                          ActiveEffect source);
  void QueueValueOverTimeTick(uint64_t id);
  void TickValueOverTime(uint64_t id);
  void EndValuesOverTime(bool death);

  // THORNSWOOD PATCH (Thornswood #8408). A Peak Value Modifier or Recover
  // effect on health, stamina or magicka: moves the maximum by maxDelta and
  // the value by currentDelta for the duration, then gives them back.
  // EndValuesOverTime ends these too, giving nothing back.
  //
  // THORNSWOOD PATCH (Thornswood #8416). On any other value the change is
  // held as it is for the duration, for the server's own reads of the value
  // (ActorCombatValues), and nothing is sent: the server keeps no current
  // value of it. effectId names the magic effect: a second one of the same
  // effect on the same value takes the first one's place, as a second potion
  // of the same kind does in the game.
  void StartHeldValueChange(espm::ActorValue av, float maxDelta,
                            float currentDelta, uint32_t seconds,
                            bool noDeathDispel, uint32_t effectId = 0,
                            uint32_t spellId = 0);
  void EndHeldValueChange(uint64_t id);

  // Thornswood #1626. Fires onDying for a death a health write is about to
  // make. std::nullopt lets the death go ahead; a value is the health share
  // a listener's refusal keeps the actor alive at. The caller checks the
  // actor (and the killer) are still the same lives afterwards.
  std::optional<float> AskBeforeDeath(MpActor* killer);

  // Thornswood #9919. See AttachAshPile.
  MpObjectReference* FindAshPile() const;
  void SendPendingKillMove(MpActor& killer);
  void SendServerStateToObservers(const IMessageBase& message,
                                  bool reliable) const;

  DeathStateContainerMessage GetDeathStateMsg(const LocationalData& position,
                                              bool isDead,
                                              bool shouldTeleport);

  void EatItem(uint32_t baseId, espm::Type t);

  bool ReadBook(uint32_t baseId);

  void ModifyActorValuePercentage(espm::ActorValue av, float percentageDelta,
                                  MpActor* aggressor = nullptr);

  void EnsureTemplateChainEvaluated(
    espm::Loader& loader,
    ChangeFormGuard::Mode mode = ChangeFormGuard::Mode::RequestSave);

  std::map<uint32_t, uint32_t> EvaluateDeathItem();
  void AddDeathItem(uint64_t expectedRuntimeIdentity);
  void SendDeathToScripts(MpForm* killer, uint64_t killerLife);
  void LoadFactions();

protected:
  void BeforeDestroy() override;
  void Init(WorldState* parent, uint32_t formId, bool hasChangeForm) override;
};
