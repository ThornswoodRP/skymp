#pragma once
#include "ActiveMagicEffectsMap.h"
#include "ActorValues.h"
#include "Appearance.h"
#include "DynamicFields.h"
#include "Equipment.h"
#include "Faction.h"
#include "FormDesc.h"
#include "Inventory.h"
#include "LocationalData.h"
#include "NiPoint3.h"
#include "Quest.h"
#include "SavedScripts.h"
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <tuple>

class MpObjectReference;
class WorldState;

struct LearnedSpells
{
  using Data = std::set<uint32_t>;

  void LearnSpell(Data::key_type baseId);

  void ForgetSpell(Data::key_type baseId);

  [[nodiscard]] size_t Count() const noexcept;

  [[nodiscard]] bool IsSpellLearned(Data::key_type baseId) const;

  std::vector<Data::key_type> GetLearnedSpells() const;

  friend bool operator==(const LearnedSpells& lhs, const LearnedSpells& rhs)
  {
    return lhs._learnedSpellIds == rhs._learnedSpellIds;
  }

  friend bool operator!=(const LearnedSpells& lhs, const LearnedSpells& rhs)
  {
    return !(lhs == rhs);
  }

  friend bool operator<(const LearnedSpells& lhs, const LearnedSpells& rhs)
  {
    return lhs._learnedSpellIds < rhs._learnedSpellIds;
  }

private:
  Data _learnedSpellIds{};
};

class MpChangeFormREFR
{
public:
  enum RecType
  {
    REFR = 0,
    ACHR = 1,
    // THORNSWOOD (Thornswood #8377). A quest's state, not a reference: its
    // formDesc is the quest's, and only 'quest' below is read from it.
    QUST = 2,
  };

  int recType = RecType::REFR;
  FormDesc formDesc;
  FormDesc baseDesc;
  NiPoint3 position = { 0, 0, 0 };
  NiPoint3 angle = { 0, 0, 0 };
  FormDesc worldOrCellDesc;
  Inventory inv;
  LearnedSpells learnedSpells;

  // THORNSWOOD PATCH (Thornswood #4579). The magic effects a disenchant at an
  // arcane enchanter taught this character, by global form id. Skyrim keeps
  // what was learned only in the client's own game, which a session starts
  // fresh, so it is kept here and handed back on arrival.
  std::set<uint32_t> learnedEnchantments;

  bool isHarvested = false;
  bool isOpen = false;
  bool baseContainerAdded = false;
  uint64_t nextRelootDatetime = 0;
  bool isDisabled = false;
  int32_t profileId = -1;
  bool isDeleted = false;
  uint32_t count = 0;

  bool isRaceMenuOpen = false;
  bool isDead = false;
  ActiveMagicEffectsMap activeMagicEffects;
  bool consoleCommandsAllowed = false;

  // 'appearanceDump' can be empty. it means nullopt.
  // "unexisting" appearance and appearance with zero entries are different
  // values in skymp due to poor design
  std::string appearanceDump;

  Equipment equipment;

  // TODO: inconsistency! save not only percentages but whole structure OR
  // have only percentages in change form struct
  ActorValues actorValues;

  float healthRespawnPercentage = 1.f;
  float magickaRespawnPercentage = 1.f;
  float staminaRespawnPercentage = 1.f;

  // Used only for player characters. See GetSpawnPoint
  LocationalData spawnPoint = { { 133857, -61130, 14662 },
                                { 0.f, 0.f, 72.f },
                                FormDesc::Tamriel() };

  float spawnDelay = 25.0f;

  std::vector<FormDesc> templateChain;

  // Used for PlayAnimation (object reference)
  // THORNSWOOD (Thornswood #8994). Saved for a placed thing, with what its
  // scripts hold: a lever that remembers it was pulled stands pulled.
  std::optional<std::string> lastAnimation;

  // THORNSWOOD (Thornswood #8994). A script switched this reference on or off
  // (Papyrus Enable and Disable), and not the gamemode. Such a switch is
  // undone when its room is put back (WorldState::PutRoomsBack). Saved.
  bool switchedByScript = false;

  // Used for SetNodeTextureSet (node, texture set desc)
  std::optional<std::map<std::string, std::string>> setNodeTextureSet;

  // Used for SetNodeScale (node, scale value)
  std::optional<std::map<std::string, float>> setNodeScale;

  // Used for SetDisplayName (object reference)
  std::optional<std::string> displayName;

  // Used for Faction (FACT) synchronization
  std::optional<std::vector<Faction>> factions;

  // THORNSWOOD (Thornswood #8377). The quest's state, in a QUST change form
  // only (Quest.h).
  std::optional<QuestState> quest;

  // THORNSWOOD (Thornswood #8402). The variables, the states and the single
  // update of the reference's scripts (SavedScripts.h), once a script on it
  // has run. A reference loaded with them gets no OnInit.
  std::optional<SavedScripts> scripts;

  // THORNSWOOD PATCH (Thornswood #3498). A reference an actor dropped: the
  // extra of the entry it was dropped as (MpObjectReference::SetPickupExtra,
  // #1719), and the moment it is deleted, in milliseconds since the epoch, or
  // 0 for never (MpObjectReference::SetDeleteDatetime). Both are saved, so a
  // drop that outlives a restart is still the piece that was dropped and
  // still goes when its time is up, even when the server was down then.
  std::optional<Inventory::ExtraData> pickupExtra;
  uint64_t deleteDatetime = 0;

  // THORNSWOOD PATCH (Thornswood #6718). The character who dropped this
  // reference, by form id, or 0. Only a character's drop is kept (their ids
  // are the server's own, 0xff000000 and up, so no load order moves them).
  // The server places a dropped item itself and every client spawns it with
  // no owner, which in a shop reads as the shop's: the dropper's client makes
  // it theirs from this (PartOne's droppedByMe). Saved, so it is still theirs
  // after a restart, for as long as the drop lasts.
  uint32_t droppedBy = 0;

  // THORNSWOOD (Thornswood #9080). Who owns this reference, as the gamemode
  // says (mp.set(id, 'owner', ...)): an NPC_ or a FACT of the load order or
  // a character, by form id, or 0 for nobody. None: owned as the load order
  // has it (MpObjectReference::OwnerOfThis). Saved.
  std::optional<uint32_t> owner;

  // THORNSWOOD (Thornswood #8582). The damage a destructible reference has
  // taken (its base record's DEST health is its whole), from hits, scripts'
  // DamageObject, explosions and its stage's own burning. Its destruction
  // stage follows from it (Destruction.h). Saved, as Skyrim saves it, so a
  // fallen lamp or a burnt oil pool stays so until something resets it.
  float destructionDamage = 0.f;

  // THORNSWOOD (Thornswood #9062). The reference's lock as the server keeps
  // it: locked or open, or nullopt while it is as its plugin places it (a
  // reference with a plugin lock, REFR XLOC, starts locked). Saved, so a
  // lock somebody picked stays open after a restart and one a script locked
  // stays locked. lockLevel is a level a script set (SetLockLevel), or
  // nullopt for the plugin's. MpObjectReference::IsLocked reads them.
  std::optional<bool> isLocked;
  std::optional<int32_t> lockLevel;

  // THORNSWOOD (Thornswood #9062). A latch on this half of a load door: a
  // press on it goes through while its lock is shut, and leaves the lock
  // shut, the way a house locked from the street is left from inside.
  // Saved with the lock. MpObjectReference::HasLockLatch reads it.
  bool lockLatch = false;

  static nlohmann::json PickupExtraToJson(
    const std::optional<Inventory::ExtraData>& extra);

  // Please update 'ActorTest.cpp' when adding new Actor-related rows

  DynamicFields dynamicFields;

  auto ToTuple() const
  {
    return std::make_tuple(
      recType, formDesc, baseDesc, position.x, position.y, position.z, angle.x,
      angle.y, angle.z, worldOrCellDesc, inv.ToJson(), isHarvested, isOpen,
      baseContainerAdded, nextRelootDatetime, isDisabled, profileId, isDeleted,
      count, isRaceMenuOpen, isDead, consoleCommandsAllowed, appearanceDump,
      equipment.ToJson(), actorValues.ToTuple(), healthRespawnPercentage,
      magickaRespawnPercentage, staminaRespawnPercentage, spawnPoint,
      dynamicFields, spawnDelay, learnedSpells, templateChain, lastAnimation,
      setNodeTextureSet, setNodeScale, displayName,
      PickupExtraToJson(pickupExtra), deleteDatetime, learnedEnchantments,
      droppedBy, quest, destructionDamage, owner, isLocked, lockLevel,
      lockLatch, scripts, switchedByScript);
  }

  static nlohmann::json ToJson(const MpChangeFormREFR& changeForm);
  static MpChangeFormREFR JsonToChangeForm(simdjson::dom::element& element);
};

// THORNSWOOD (Thornswood #8402). SavedScripts.h, as a change form writes it.
nlohmann::json SavedScriptsToJson(const SavedScripts& saved);
SavedScripts SavedScriptsFromJson(const simdjson::dom::element& element);

#define MpChangeForm MpChangeFormREFR

inline bool operator==(const MpChangeFormREFR& lhs,
                       const MpChangeFormREFR& rhs)
{
  return lhs.ToTuple() == rhs.ToTuple();
}

inline bool operator!=(const MpChangeFormREFR& lhs,
                       const MpChangeFormREFR& rhs)
{
  return !(lhs == rhs);
}

inline bool operator<(const MpChangeFormREFR& lhs, const MpChangeFormREFR& rhs)
{
  return lhs.ToTuple() < rhs.ToTuple();
}
