#pragma once
#include "ChangeFormGuard.h"
#include "FormIndex.h"
#include "Grid.h"
#include "Inventory.h"
#include "JsonUtils.h"
#include "LocationalData.h"
#include "MessageBase.h"
#include "MpChangeForms.h"
#include "MpForm.h"
#include "Primitive.h"
#include "libespm/Loader.h"
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <simdjson.h>
#include <string>
#include <tuple>
#include <vector>

#include "CreateActorMessage.h"
#include "Destruction.h"
#include "UpdatePropertyMessage.h"

struct GridPosInfo
{
  uint32_t worldOrCell = 0;
  int16_t x = 0;
  int16_t y = 0;

  friend bool operator==(const GridPosInfo& lhs, const GridPosInfo& rhs)
  {
    return std::make_tuple(lhs.worldOrCell, lhs.x, lhs.y) ==
      std::make_tuple(rhs.worldOrCell, rhs.x, rhs.y);
  }
};

class MpActor;
class WorldState;
class OccupantDestroyEventSink;
class OccupantDisableEventSink;

class FormCallbacks;

class FormCallbacks;

enum class VisitPropertiesMode
{
  OnlyPublic,
  All
};

enum class SetPosMode
{
  // Will save pos from time to time
  CalledByUpdateMovement,

  // The server's own NPC movement (MpActor::UpdateServerMovement). Never
  // saves on its own: the gamemode saves a server NPC when it takes it on and
  // when a fight or a flight starts or ends, never while it wanders
  // (Thornswood #3180). The 30-second save above, meant for a player's
  // movement, rewrote every walking NPC's change form twice a minute.
  CalledByServerMovement,

  // Will save pos immediately
  Other
};

// Corresponding string is a constant name without "kVariable_" prefix
// Keep in sync with MpObjectReference::GetAnimationVariableBool
enum class AnimationVariableBool
{
  kInvalidVariable,
  kVariable_bInJumpState,
  kVariable__skymp_isWeapDrawn,
  kVariable_IsBlocking,
  kVariable_IsSneaking,
  kVariable_IsSprinting,
  kNumVariables
};

using SetAngleMode = SetPosMode;

class MpObjectReference
  : public MpForm
  , public FormIndex
  , protected ChangeFormGuard
{
  friend class OccupantDestroyEventSink;
  friend class OccupantDisableEventSink;

public:
  static const char* Type() { return "ObjectReference"; }
  const char* GetFormType() const override { return "ObjectReference"; }

  MpObjectReference(const LocationalData& locationalData,
                    const FormCallbacks& callbacks, uint32_t baseId,
                    std::string baseType,
                    std::optional<NiPoint3> primitiveBoundsDiv2 = std::nullopt,
                    Primitive::Shape primitiveShape = Primitive::Shape::Box);

  static constexpr const char* kFurniturePlacementMarker =
    "thornswoodFurniturePlacement";
  void PrepareFurniturePlacement(const std::string& marker);
  // A ferry deck is a separately marked dynamic STATIC, staged disabled at
  // its real exterior location. A caller must settle its identity before
  // enabling it or advancing its authoritative transform.
  static constexpr const char* kFerryDeckMarker = "thornswoodFerryDeckMarker";
  void PrepareFerryDeck(const std::string& marker);
  bool IsFerryDeck(const std::string& marker) const;
  void MoveFerryDeck(const std::string& marker, const NiPoint3& pos, float yaw);

  // Thornswood #8917. A plugin reference placed initially disabled starts
  // disabled, as every person's own game holds it, until a script enables
  // it. Before it is added to the world, as PrepareFurniturePlacement.
  void PrepareInitiallyDisabled();

  const NiPoint3& GetPos() const;
  const NiPoint3& GetAngle() const;
  // GetAngle() in radians, as a trigger volume is built from them.
  NiPoint3 GetAngleRadians() const;
  const FormDesc& GetCellOrWorld() const;
  const uint32_t& GetBaseId() const;
  const std::string& GetBaseType() const;
  const Inventory& GetInventory() const;
  const bool& IsHarvested() const;
  const bool& IsOpen() const;
  const bool& IsDisabled() const;
  const bool& IsDeleted() const;
  const uint32_t& GetCount() const;
  float GetTotalItemWeight() const;
  std::chrono::system_clock::duration GetRelootTime() const;
  bool GetAnimationVariableBool(const char* name) const;
  // The same without looking the name up (Thornswood #9058: read once for
  // every person a move is relayed to).
  bool GetAnimationVariableBool(AnimationVariableBool variable) const;
  bool IsPointInsidePrimitive(const NiPoint3& point) const;
  bool HasPrimitive() const;
  // THORNSWOOD (Thornswood #8991). Whether the primitive is a trigger inside
  // the model the reference is drawn with (a pressure plate), not an XPRM
  // box of its own. Such a reference is something people see, so it is
  // sent to them like any other.
  bool IsPrimitiveInModel() const;
  // THORNSWOOD (Thornswood #9022). How many references stand inside this
  // reference's trigger volume now: the game's
  // ObjectReference.GetTriggerObjectCount, which a pressure plate's script
  // asks once a second.
  int GetTriggerObjectCount() const;
  FormCallbacks GetCallbacks() const;
  bool HasScript(const char* name) const;
  bool IsActivationBlocked() const;
  bool GetTeleportFlag() const;

  // THORNSWOOD PATCH (Thornswood #6253). A plugin's placed reference, not an
  // actor, whose change form nothing has written since it was loaded: no
  // saved change form, no edit since. Every client's own plugins place it
  // just so, so a client is told nothing of it (PartOne's onSubscribe).
  bool IsAsThePluginsPlaceIt() const;

  // THORNSWOOD (Thornswood #9953). Tells the scripts that their cell is
  // detached (OnCellDetach) when the last person near has gone. Called by
  // WorldState::DetachWhenNobodyNear.
  void DetachIfNobodyNear();

  // Whether a move or a turn asks for a save: a player's movement once its
  // last save is 30 seconds old, the server's own NPC movement never, and
  // anything else at once (SetPosMode says why).
  static ChangeFormGuard::Mode SaveModeFor(bool isLocationSaveNeeded,
                                           SetPosMode setPosMode);

  virtual void VisitProperties(CreateActorMessage& message,
                               VisitPropertiesMode mode);
  virtual void Activate(MpObjectReference& activationSource,
                        bool defaultProcessingOnly = false,
                        bool isSecondActivation = false);
  virtual void Disable();
  virtual void Enable();

  // THORNSWOOD (the Server Mechanics package's dungeon reward containers).
  // A chest a built dungeon pays out of: its state is the private property
  // below, {"runId", "grantId", "ready"}, the same the gamemode's dungeon
  // block writes, so a chest it prepared before this engine reads the same.
  // ConfigureDungeonReward takes the gamemode's command as JSON:
  //   {"operation":"prepare","runId"}            empties it for a run
  //   {"operation":"apply","runId","grantId","entries":[{baseId,count}]}
  //   {"operation":"open","runId","grantId"}     lets it be opened
  // each one change form edit, each safe to send again. A reward chest that
  // is not ready refuses every activation before the gamemode hears of it.
  static constexpr const char* kDungeonRewardProperty =
    "private.thornswoodDungeonReward";
  bool IsDungeonRewardContainer() const;
  bool IsDungeonRewardReady() const;
  void ConfigureDungeonReward(const std::string& commandJson);

  void SetPos(const NiPoint3& newPos,
              SetPosMode setPosMode = SetPosMode::Other);
  void SetAngle(const NiPoint3& newAngle,
                SetAngleMode setAngleMode = SetAngleMode::Other);
  void SetHarvested(bool harvested);
  void SetOpen(bool open);
  // THORNSWOOD (Thornswood #8348). Each says whether the item moved: false
  // when the gamemode refused it, a throw when the engine did. The client's
  // request is answered in ActionListener (AnswerMove).
  bool PutItem(MpActor& actor, const Inventory::Entry& entry);
  bool TakeItem(MpActor& actor, const Inventory::Entry& entry);
  void SetRelootTime(std::chrono::system_clock::duration newRelootTime);
  void SetChanceNoneOverride(uint8_t chanceNone);
  void SetCellOrWorld(const FormDesc& worldOrCell);
  void SetAnimationVariableBool(AnimationVariableBool animationVariableBool,
                                bool value);
  void SetActivationBlocked(bool blocked);
  void ForceSubscriptionsUpdate();
  void SetPrimitive(const NiPoint3& boundsDiv2, Primitive::Shape shape);
  // THORNSWOOD (Thornswood #8991). Makes the triggers of the model the
  // reference is drawn with its primitive, scaled already: a point is
  // inside when it is inside any of them, as the game fires the reference's
  // OnTriggerEnter from each of its model's phantoms.
  void SetModelTriggers(const std::vector<Primitive::ModelTrigger>& triggers);
  void UpdateHoster(uint32_t newHosterId);
  // THORNSWOOD (Thornswood #6247). Tells one listener whether somebody
  // else hosts this, as UpdateHoster tells all of them.
  void SendIsHostedByOther(MpActor& listener, bool hostedByOther);
  void SetPropertyValueDump(const std::string& propertyName,
                            const std::string& valueDump,
                            bool isVisibleByOwner, bool isVisibleByNeighbor);
  // THORNSWOOD PATCH (Thornswood #8157). A session property is a value for
  // the game of the person on this actor, for as long as they are on it:
  // sent like any other property (VisitProperties and the same messages),
  // never part of the change form, so never saved, and forgotten by
  // ForgetSessionProperties when their session on the actor ends (PartOne:
  // a disconnect, or SetUserActor moving them to another actor or to none).
  // The gamemode builds such values from what is live, such as pages other
  // people share with you, so a saved copy would outlive the sharing.
  void SetSessionPropertyValueDump(const std::string& propertyName,
                                   const std::string& valueDump,
                                   bool isVisibleByOwner,
                                   bool isVisibleByNeighbor);
  const std::string& GetSessionPropertyValueDump(
    const std::string& propertyName) const;
  void ForgetSessionProperties();
  // ONE SHOT, 23 Dec 2026, deleted in the next release (Thornswood #8157).
  // Takes a saved value of this name out of the change form, and saves the
  // form without it. True when there was one. See
  // PartOne::ForgetSavedValuesOf.
  bool ForgetSavedPropertyValue(const std::string& propertyName);
  // THORNSWOOD (Thornswood #10249). Goods this container shows to one actor
  // besides what it holds, for things the gamemode keeps a record of itself:
  // a dungeon's loot, a body's, a hold's drop box. They are sent with the
  // contents as the actor opens it, in no save, and nobody else sees them.
  // Taking one asks onTakeItem, and a yes puts it in the taker's pack. Set
  // while the gamemode answers the press (onActivate); a new press, closing
  // it and leaving the game each clear them. Empty goods clear them too,
  // except in registerOnly mode. There, the gamemode's durable register
  // owns every transfer, even the first deposit in an empty box. A move
  // sends onGoodsMove and never adds a second copy to either inventory.
  void SetGoodsShownTo(uint32_t actorId, const Inventory& goods,
                       bool registerOnly = false);
  bool UsesGoodsRegister(uint32_t actorId) const;
  Inventory GetGoodsShownTo(uint32_t actorId) const;
  struct GoodsView
  {
    Inventory goods;
    bool registerOnly = false;
  };
  std::map<uint32_t, GoodsView> GetGoodsShown() const;
  // The take itself, once onTakeItem has let it go on (TakeItemEvent).
  void GiveShownGoods(MpActor& taker, const Inventory::Entry& entry);
  void SetTeleportFlag(bool value);
  void SetPosAndAngleSilent(const NiPoint3& pos, const NiPoint3& rot);
  void SendPlacedTransform();
  void Delete();
  void SetCount(uint32_t count);

  // If you want to completely remove ObjectReference from the grid you need
  // toUnsubscribeFromAll and then RemoveFromGridAndUnsubscribeAll. Do not use
  // any of these functions without another in new code if you have no good
  // reason for this.
  void UnsubscribeFromAll();
  void RemoveFromGridAndUnsubscribeAll();

  void SetInventory(const Inventory& inv);
  // Validate a prospective pack before any debit or save. Existing packs
  // above their skill limit may shrink or keep their current bow count.
  void CheckInventoryAdmission(const Inventory& next,
                               bool settlingMerchantCredit = false,
                               const Inventory* before = nullptr) const;
  void CheckItemsAdmission(const Inventory& before,
                           const std::vector<Inventory::Entry>& additions) const;
  // THORNSWOOD (Thornswood #5814). Two references' inventories set together,
  // each as SetInventory sets one (an actor's equipment record loses the
  // worn pieces its new pack lacks), or neither. Two SetInventory calls
  // could not do that: each one's save request and send come after its
  // pack is set, so a throw from the first left the first pack written and
  // the second not. Here both new states, both save snapshots and both queue
  // entries are made first, and only then are both packs set and both saves
  // queued, by steps that cannot fail. The owners are told afterwards; a
  // failure to tell one is logged and does not undo or stop anything.
  // True when both are set and both saves are queued in the same batch.
  // saleKind marks a direct item sale: 1 first sells, 2 second sells,
  // 3 first sells to the company (the goods leave the world). The seller
  // counters are validated from the pack changes and saved with both packs.
  // False, with neither changed, when either reference cannot be saved now
  // (it is still loading, or is no longer the world's form for its id).
  // Throws, with neither changed, for one reference given twice or two
  // references of different worlds.
  static bool SetInventoriesTogether(MpObjectReference& first,
                                     const Inventory& firstInventory,
                                     MpObjectReference& second,
                                     const Inventory& secondInventory,
                                     uint32_t saleKind = 0);
  static constexpr const char* kInventoryReceiptProperty = "_inventoryReceipt";
  // THORNSWOOD (Thornswood #9919). A body's ash pile and the pile's body
  // (MpActor::AttachAshPile), by form id.
  static constexpr const char* kAshPileProperty = "_skympAshPile";
  static constexpr const char* kAshPileBodyProperty = "_skympAshPileBody";
  // THORNSWOOD (Thornswood #9920). On a copy of a person: whose it is
  // (MpActor::CopyPerson), by form id.
  static constexpr const char* kCopiedPersonProperty = "_skympCopiedPerson";
  const std::string& GetInventoryReceiptDump() const;
  static void ValidateTransactionInventory(const Inventory& inventory);
  struct InventoryPropertyChange
  {
    std::string name;
    std::string expectedDump;
    std::string replacementDump;
    uint64_t expectedLifeGeneration = 0;
    std::optional<uint64_t> expectedRuntimeIdentity;
  };
  bool CompareAndSetInventory(const Inventory& expected,
                               const std::string& expectedReceipt,
                               const Inventory& replacement,
                               uint64_t sequence,
                               const InventoryPropertyChange* property = nullptr,
                               const Inventory& received = Inventory(),
                               uint32_t handedTo = 0);
  // THORNSWOOD PATCH (Thornswood #3026). An entry's extra data may come with
  // it (a crafted garment's name), so a named entry is added as itself.
  void AddItem(uint32_t baseId, uint32_t count,
               const Inventory::ExtraData& extraData = Inventory::ExtraData());
  // Add one successful brew batch to the pack and the private activity record.
  void AddCraftedPotion(uint32_t baseId, uint32_t count,
                       const Inventory::ExtraData& extraData);
  void AddItems(const std::vector<Inventory::Entry>& entries);
  void RemoveItem(uint32_t baseId, uint32_t count, MpObjectReference* target);
  // onArrival, when given, changes each entry as target gets it (Thornswood
  // #9080: a take gives the item its owner, see OwnerOfTaken).
  using Arrival = std::function<void(Inventory::Entry&)>;
  void RemoveItems(const std::vector<Inventory::Entry>& entries,
                   MpObjectReference* target = nullptr,
                   const Arrival& onArrival = Arrival());
  // THORNSWOOD (Thornswood #8405). Throws, as RemoveItems would and with its
  // words, when this can't give the entries (to target, when there is one):
  // it holds too few, they are an NPC's inherited gear, or the target can't
  // take them. Changes nothing. RemoveItems asks it first, and so do the
  // moves that ask the gamemode, so the gamemode hears only moves that then
  // happen.
  void CheckCanGive(const std::vector<Inventory::Entry>& entries,
                    const MpObjectReference* target = nullptr,
                    const Arrival& onArrival = Arrival()) const;
  void RemoveAllItems(MpObjectReference* target = nullptr);

  // THORNSWOOD (Thornswood #8404). Items with their own reference
  // (Inventory::Entry::reference). After this form's inventory changes,
  // NoteGainedItems tells each such item it now holds that its container
  // changed (OnContainerChanged, to its scripts and its aliases' scripts) and
  // records where it is (WorldState::SetItemHolder); NoteLostItems then
  // deletes each one it held that went to no other inventory and not into
  // the world: it was used up, as the game deletes it. before is
  // GetInventory().References() from before the change. Gained items are
  // noted before lost ones when two forms change together, so an item that
  // moved is never taken for one that went. With handedTo, the lost items
  // went to that form (a trade that gives them over later, a merchant's):
  // they are recorded there, not deleted, and its NoteGainedItems then has
  // nothing more to tell.
  void NoteGainedItems(const std::vector<uint32_t>& before);
  void NoteLostItems(const std::vector<uint32_t>& before,
                     uint32_t handedTo = 0);
  void SendContainerChanged(uint32_t itemRefId, uint32_t newHolderId,
                            uint32_t oldHolderId);

  // Moves the item with its own reference itemRefId, wherever it is, into
  // to's inventory, or out of its inventory to nowhere (used up) when to is
  // null: a script's AddItem or RemoveItem of the reference. False when
  // itemRefId is no such item.
  static bool MoveOwnItem(WorldState& world, uint32_t itemRefId,
                          MpObjectReference* to);

  // The item with its own reference itemRefId here is an ordinary one from
  // now on. WorldState::LetGoOfReusedItemIds, and out with it.
  void LetGoOfItemReference(uint32_t itemRefId);

  // Puts the base record's contents in the inventory once (a container's
  // when it is first opened, an actor's at Init). Public for a quest that
  // creates an item in a container nobody opened yet (Thornswood #8404):
  // AddItems marks the contents added.
  void EnsureBaseContainerAdded(espm::Loader& espm);
  void RelootContainer();
  void RegisterProfileId(int32_t profileId);
  void RegisterPrivateIndexedProperty(
    const std::string& propertyName,
    const std::string& propertyValueStringified);

  static void Subscribe(MpObjectReference* emitter,
                        MpObjectReference* listener);
  static void Unsubscribe(MpObjectReference* emitter,
                          MpObjectReference* listener);

  // THORNSWOOD (Thornswood #8994). A placed thing its scripts, or a script
  // elsewhere, moved or switched, or that somebody broke (#8918), and the way
  // back to how its plugin places it: WorldState::PutRoomsBack asks both.
  void NoteSwitchedByScript();
  bool IsAnybodyNear() const;
  bool HasRoomChanges() const;
  static bool HasRoomChanges(const MpChangeForm& changeForm);
  void PutBackAsPlaced();
  void SetLastAnimation(const std::string& lastAnimation);
  // THORNSWOOD PATCH (Thornswood #9536). The animation PlayAnimation or
  // PlayAnimationAndWait last played on this reference, as each client that
  // streams it in is shown it; empty if none has since it was loaded.
  const std::optional<std::string>& GetLastAnimation() const noexcept
  {
    return ChangeForm().lastAnimation;
  }
  void SetNodeTextureSet(const std::string& node,
                         const espm::LookupResult& textureSet,
                         bool firstPerson);
  void SetNodeScale(const std::string& node, float scale, bool firstPerson);
  void SetDisplayName(const std::optional<std::string>& newName);

  // THORNSWOOD (Thornswood #8582). Skyrim's destruction stages, kept here
  // (Destruction.h): the stage as Papyrus numbers it (0 undamaged), the
  // damage taken, and damage dealt to it. DamageObject does nothing to a
  // reference whose base has no destruction data, to one already destroyed,
  // or to outside damage its stage refuses; it returns whether the damage
  // was taken. Each stage it enters sets off that stage's explosion,
  // disables the reference when the stage says so, starts the stage's own
  // damage per second and sends OnDestructionStageChanged, and every client
  // that sees the reference is told its stage.
  int GetDestructionStage() const;
  float GetDestructionDamage() const;
  bool DamageObject(float damage, Destruction::DamageKind kind);
  void ClearDestruction();
  // THORNSWOOD (Thornswood #8918). A reference the gamemode gave a reloot
  // time (the "relootTime" property) comes back when it has passed since
  // destruction first took it to a stage, as Skyrim brings it back when its
  // cell resets: DoReloot mends it, shows it again where a stage disabled it,
  // and sends it OnReset. One with no reloot time of its own stays as
  // destruction left it until its room is put back (WorldState::PutRoomsBack).
  // The actor a script names as the cause of what this reference does
  // (SetActorCause): its explosions are that actor's. 0 for none.
  void SetActorCause(uint32_t actorId);
  uint32_t GetActorCause() const;

  // THORNSWOOD (Thornswood #9062). Locks on the server. Every person's game
  // used to keep its own copy of each lock: two people at one locked chest
  // each found it locked, a lock one of them picked stayed shut for the
  // other, and nothing was kept over a restart. Now the server keeps each
  // lock (MpChangeFormREFR::isLocked), starting from the one the plugin
  // places (REFR XLOC), and tells every game near it.
  //
  // The two halves of a load door share one lock in the game, and the
  // plugins put it on one half only (239 locked pairs in Skyrim.esm, never
  // both halves), so a door half with no lock of its own answers with its
  // other half's, and a change to the pair is kept on the half that holds
  // the lock (LockHolder) and told about both.
  //
  // HasLock: whether there is a lock here at all. IsLocked: whether it is
  // shut. GetLockLevel: the game's level (255 is Requires Key). GetLockKey:
  // the key that opens it, by global form id, or 0.
  bool HasLock() const;
  bool IsLocked() const;
  int32_t GetLockLevel() const;
  uint32_t GetLockKey() const;
  // A script's Lock and Unlock (Papyrus Lock), or the gamemode: shuts or
  // opens the lock for everybody, putting one on a reference that had none
  // when it shuts.
  void SetLocked(bool locked);
  void SetLockLevel(int32_t level);
  // A person's game says the lock opened there: they won the lockpicking
  // game, or their key opened it. The lock opens for everybody when they
  // could have opened it: they are near it in its cell or world, and they
  // carry its key, or a lockpick when the lock is not Requires Key. True
  // when it is open now. Otherwise their game is told it is still locked,
  // unless tellRefused is false: a press that carried the opening is
  // refused, and told, by the activation that follows it.
  bool OpenLock(MpActor& actor, bool tellRefused = true);
  // THORNSWOOD (Thornswood #9463). A person's game says count lockpicks
  // broke on this reference's lock. Skyrim takes them from the pack there,
  // so the server takes them from its own copy when the person is near this
  // reference in its cell or world: never more than they carry. Returns the
  // number taken.
  uint32_t BreakLockpicks(MpActor& actor, uint32_t count);
  // A latch on this half of a load door (Thornswood #9062, Patrick, 14 Dec
  // 2026: "they can exit the door but it won't unlock it, just locked only
  // from the outside"). A press on a latched half goes through while the
  // pair's lock is shut and leaves it shut, so a lock keeps people out and
  // never shuts them in. Kept on this half, not on the pair, and saved.
  // HasLockLatch is false for a door that does not teleport, which is one
  // door from both sides.
  //
  // The plugins latch a half too (Thornswood #9550): a lock a plugin places
  // on one half of a load door (REFR XLOC, never on both halves) is that
  // side's, so the half with no lock of its own is latched while the pair's
  // lock is still as the plugin placed it. A barred door lets people out
  // from inside and stays barred outside, and a locked house lets out
  // whoever is in it. Once the server turns the lock (a pick, a key, a
  // script, the gamemode's claimed building) only SetLockLatch latches.
  void SetLockLatch(bool latch);
  bool HasLockLatch() const;

  // THORNSWOOD (Thornswood #9055, after upstream SkyMP pull request 2508).
  // Who hears this reference and whom it hears. Only a pairing with an actor
  // listener is kept (GetActorListeners); the rest is read off the grid when
  // asked, so each is a new set and the calls are not for a hot path.
  std::set<MpObjectReference*> GetListeners() const;
  std::set<MpObjectReference*> GetEmitters() const;

  // uses default reloot time if nullopt passed
  void RequestReloot(
    std::optional<std::chrono::system_clock::duration> time = std::nullopt);
  void DoReloot();
  std::shared_ptr<std::chrono::time_point<std::chrono::system_clock>>
  GetNextRelootMoment() const;

  virtual MpChangeForm GetChangeForm() const;
  virtual void ApplyChangeForm(const MpChangeForm& changeForm);
  const DynamicFields& GetDynamicFields() const;

  // This method removes ObjectReference from a current grid and doesn't attach
  // to another grid
  void SetCellOrWorldObsolete(const FormDesc& worldOrCell);

  using Visitor = std::function<void(MpObjectReference*)>;
  void VisitNeighbours(const Visitor& visitor);

  void SendInventoryUpdate();

  // THORNSWOOD PATCH (Thornswood #3159). Whether this container is in the
  // actor's open bench stock (MpActor::BenchStock), so a change to what it
  // holds is sent to that actor too. MpActor keeps it in step.
  void SetBenchStockReader(uint32_t actorId, bool reading);

  // The extra (name, enchantment, charge, poison, soul, health) of the entry
  // this reference was dropped as. The pickup adds the item with it, so a
  // piece picked up is the piece that was dropped (Thornswood #1719).
  // It is saved with the reference, so it outlives a restart (Thornswood
  // #3498).
  void SetPickupExtra(const std::optional<Inventory::ExtraData>& extra);
  const std::optional<Inventory::ExtraData>& GetPickupExtra() const noexcept;

  // THORNSWOOD PATCH (Thornswood #6718). The character who dropped this
  // reference, or 0 (MpChangeFormREFR::droppedBy). Saved with it.
  void SetDroppedBy(uint32_t characterFormId);
  uint32_t GetDroppedBy() const noexcept;

  /*
    THORNSWOOD (Thornswood #9080). Who owns what is taken.

    The server works out the owner of every item taken out of this reference
    (a container, or a body) or picked up off the ground as this reference,
    and keeps it on the entry the taker gets (Inventory::ExtraData::owner),
    so the item is marked stolen exactly when it was taken from somebody.

    OwnerOfThis is who owns this reference, by form id, or 0 for nobody:
      - off the ground (fromGround), the character who dropped it there,
        first: what a person dropped is theirs wherever it lies;
      - who the gamemode said (SetOwner, mp.set(id, 'owner', ...));
      - a body: the character's own (taking from a person, alive or not, is
        theft from them); an NPC's body is nobody's, as in the game;
      - the owner the load order writes on the reference (XOWN);
      - the owner of the interior cell it is in (the cell's XOWN), which is
        what the game falls back to.
    SetOwner(std::nullopt) goes back to the load order's; GetOwnerSet says
    what the gamemode set, if anything.

    OwnerOfTaken is the owner an item of this reference has once taker has
    it: the owner the item already had (stolen goods stay stolen, whoever
    takes them on), or else this reference's; and none (0) when that is the
    taker: the taker themselves, a faction they are in, or the game's player
    and its faction, which every person is.

    OwnerOfPut is the owner an item a person puts in this container keeps:
    the owner it already had (stolen goods stay stolen), or else the person
    who put it, when this container is somebody else's. So what a person
    puts in a chest that is not theirs is still theirs: taking it back is no
    theft, and anybody else who takes it steals it from them. A gift put in
    another person's pack (this a body) is that person's, with no owner.
  */
  void SetOwner(std::optional<uint32_t> owner);
  std::optional<uint32_t> GetOwnerSet() const noexcept;
  uint32_t OwnerOfThis(bool fromGround) const;
  uint32_t OwnerOfTaken(const Inventory::ExtraData& item,
                        MpObjectReference& taker, bool fromGround) const;
  static bool IsOwnedBy(MpObjectReference& taker, uint32_t owner);
  uint32_t OwnerOfPut(const Inventory::ExtraData& item, MpActor& putter) const;
  // Gives each entry putter puts here its OwnerOfPut, for RemoveItems.
  Arrival ArrivalOfPut(MpActor& putter);

  // THORNSWOOD PATCH (Thornswood #3498). The reference is deleted at `when`,
  // on the world's timer clock. The moment is saved with the reference, so
  // ApplyChangeForm sets the timer again after a restart, and a moment that
  // passed while the server was down deletes it on the first tick.
  void SetDeleteDatetime(std::chrono::system_clock::time_point when);
  const std::vector<MpActor*>& GetActorListeners() const noexcept;

  static const char* GetPropertyPrefixPrivate() noexcept { return "private."; }
  static const char* GetPropertyPrefixPrivateIndexed() noexcept
  {
    return "private.indexed.";
  }

  void SendPapyrusEvent(const char* eventName,
                        const VarValue* arguments = nullptr,
                        size_t argumentsCount = 0,
                        MpActor* eventActor = nullptr) override;

  // THORNSWOOD (Thornswood #8402). Saves the variables and states of the
  // reference's scripts with it (MpChangeForm::scripts) when they changed
  // since it last did. The world calls it after each event and call it gives
  // the scripts, and before it stops.
  void SaveScriptsIfChanged();

  // Form.RegisterForSingleUpdate: OnUpdate in that many seconds, the one
  // waiting before it put off. Saved with the reference, so it still comes
  // after a restart (at once when its time passed while the server was
  // down).
  void RegisterForSingleUpdate(double seconds);

  // THORNSWOOD (Thornswood #9664). Form.RegisterForUpdate: OnUpdate every
  // that many seconds until UnregisterForUpdate, in place of the one waiting
  // before it. Saved as the single one is.
  void RegisterForUpdate(double seconds);
  void UnregisterForUpdate();

protected:
  void Init(WorldState* parent, uint32_t formId, bool hasChangeForm) override;

  void SendMessageToActorListeners(const IMessageBase& msg,
                                   bool reliable) const;
  void VisitCurrentActorListeners(const std::function<void(MpActor&)>& visitor) const;

private:
  void NotifyReferenceSwitched();
  void SendOnLoadIfShown(MpActor* arrived = nullptr);
  static bool IsPersonHere(const MpActor* actor);
  // Thornswood #8402. Sets the timer of the single update due at dueMs
  // (milliseconds since the Unix epoch), in place of any set before.
  // Thornswood #9664: SavedScripts::updateInterval.
  void ArmUpdate(int64_t dueMs, int64_t intervalMs);
  void RegisterUpdate(double seconds, bool repeats);
  // Nothing waits any more, in what is saved.
  void ForgetUpdate();

  void AddItemWithCraftActivity(uint32_t baseId, uint32_t count,
                                const Inventory::ExtraData& extraData,
                                bool craftedPotion);
  void AddContainerObject(const espm::CONT::ContainerObject& containerObject,
                          std::map<uint32_t, uint32_t>* itemsToAdd);
  void InitScripts();
  // The references in the 3 by 3 cells around the cell this one was last
  // put in on the grid, as they are now, sorted; empty if it never was.
  // Loads nothing.
  std::vector<MpObjectReference*> NeighboursOfGridSpot() const;
  static bool IsListenerOf(const MpObjectReference* emitter,
                           const MpObjectReference* listener);
  static bool MayPair(const MpObjectReference* a, const MpObjectReference* b);
  void SendOpenContainer(uint32_t refId, bool plainPack = false);
  void CheckInteractionAbility(MpObjectReference& ac);
  bool IsLocationSavingNeeded() const;
  bool LockLetsPress(MpObjectReference& activationSource);
  void ProcessActivateNormal(MpObjectReference& activationSource);
  bool ProcessActivateSecond(MpObjectReference& activationSource);
  void GivePickupItemsToActivationSource(MpObjectReference& activationSource,
                                         const espm::LookupResult& base);
  void SendPickUpItemEvent(MpObjectReference& activationSource,
                           uint32_t baseId, uint32_t count,
                           uint32_t owner = 0);
  void ActivateChilds();
  // THORNSWOOD (Thornswood #10249). Who has this open: any number of actors
  // for a container, one (occupant) for a seat or somebody's pack.
  bool HasOpen(const MpActor& actor) const;
  void AddOpener(MpActor& actor);
  // Both answer whether the actor had it open. RemoveOpener is for an actor
  // that closes it, ForgetOpener for one that is leaving the game, whose
  // sinks are being walked.
  bool RemoveOpener(MpActor& actor);
  bool ForgetOpener(MpActor& actor);
  uint32_t CountShownTo(const MpActor& actor,
                        const Inventory::Entry& entry) const;
  void AskGoodsRegister(MpActor& actor, const Inventory::Entry& entry,
                        bool take);
  bool CheckIfObjectCanStartOccupyThis(MpObjectReference& activationSource,
                                       float occupationReach);

  bool everSubscribedOrListened = false;

  // THORNSWOOD (Thornswood #9055, after upstream SkyMP pull request 2508).
  // The actors that hear this reference, each once. This is the only record
  // of a pairing: one with an object listener sends nothing and is kept
  // nowhere, and whom an actor hears is read off the grid (GetEmitters).
  // Every reference used to keep a set of its listeners and a set of its
  // emitters besides, so each pairing of an actor with an object, every
  // server NPC with every plugin reference near it among them, cost four
  // set nodes on top of this array.
  std::vector<MpActor*> actorListenerArray;

  // Where this reference was last put on the grid. It is kept when the
  // reference leaves the grid (disabled, another cell or world), so the next
  // subscriptions update knows whom it left, and a reference off the grid
  // still knows whom it hears.
  struct GridSpot
  {
    uint32_t worldOrCell = 0;
    int16_t x = 0;
    int16_t y = 0;
  };
  std::optional<GridSpot> gridSpot;
  bool onGrid = false;

  // The following keys were originally formIds, but changed to pointers for
  // the sake of performance. Luckily, the server never releases objects, so
  // the pointers are always valid.
  // TODO: ensure primitivesWeAreInside is freed correctly
  std::unique_ptr<std::map<MpObjectReference*, bool /* wasInside */>>
    emittersWithPrimitives;
  std::unique_ptr<std::set<MpObjectReference*>> primitivesWeAreInside;

  std::string baseType;
  uint32_t baseId = 0;
  MpActor* occupant = nullptr;
  std::shared_ptr<OccupantDestroyEventSink> occupantDestroySink;
  std::shared_ptr<OccupantDisableEventSink> occupantDisableSink;
  std::optional<std::chrono::system_clock::duration> relootTimeOverride;
  std::unique_ptr<uint8_t> chanceNoneOverride;
  bool activationBlocked = false;

  void ArmDeleteTimer(uint64_t deleteDatetimeMs);
  // Thornswood #9567: this character's id off WorldState's profile index.
  void ForgetProfileIndex();
  // Thornswood #8582: the current stage's own damage, once a second while
  // the stage has any (Destruction.h).
  void ArmDestructionSelfDamage();
  float DestructionSelfDamagePerSecond() const;
  void SendDestructionProperty();
  // Thornswood #8918: what a reloot does to a reference destruction used.
  void PutDestructionBack();
  // Whole again, and shown where a stage disabled it; false when it was not
  // broken.
  bool MendDestruction();

  // Thornswood #9062. See HasLock. holderId is the half whose lock it is.
  struct LockState
  {
    bool has = false;
    bool locked = false;
    int32_t level = 0;
    uint32_t key = 0;
    uint32_t holderId = 0;
    // The server turned it (MpChangeFormREFR::isLocked is set): it is no
    // longer only the lock the plugin placed.
    bool turned = false;
    // A script on the server set its level (MpChangeFormREFR::lockLevel is
    // set), which every game is told (Thornswood #9672).
    bool leveled = false;
  };
  LockState OwnLock() const;
  LockState PartnerLock() const;
  LockState ReadLock() const;
  MpObjectReference& LockHolder();
  MpObjectReference* LoadedLockPartner() const;
  bool HasPluginLatch() const;
  void SendLockProperty();
  void SendLockLatchProperty();
  void SendLockLevelProperty();
  void SendLockPropertyTo(MpActor& actor);
  std::string LockPropertyDump() const;

  struct Impl;
  std::shared_ptr<Impl> pImpl;

protected:
  void BeforeDestroy() override;
  UpdatePropertyMessage CreatePropertyMessage_(MpObjectReference* self,
                                               const char* name,
                                               const std::string& valueDump);
  UpdatePropertyMessage PreparePropertyMessage_(MpObjectReference* self,
                                                const char* name,
                                                const std::string& valueDump);

  const std::shared_ptr<FormCallbacks> callbacks;
};
