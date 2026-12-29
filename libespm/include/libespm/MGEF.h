#pragma once
#include "ActorValue.h"
#include "CTDA.h"
#include "RecordHeader.h"
#include <vector>

#pragma pack(push, 1)

namespace espm {

class MGEF final : public RecordHeader
{
public:
  static constexpr auto kType = "MGEF";

  enum class EffectType : uint32_t
  {
    ValueMod = 0,
    Script,
    Dispel,
    CureDisease,
    Absorb,
    Dual,
    Calm,
    Demoralize,
    Frenzy,
    Disarm,
    CommandSummoned,
    Invisibility,
    Light,
    Lock = 15,
    Open,
    BoundWeapon,
    SummonCreature,
    DetectLife,
    Telekinesis,
    Paralysis,
    Reanimate,
    SoulTrap,
    TurnUndead,
    Guide,
    WerewolfFeed,
    CureParalysis,
    CureAddiction,
    CurePoison,
    Concussion,
    ValueAndParts,
    AccumulateMagnitude,
    Stagger,
    PeakValueMod,
    Cloak,
    Werewolf,
    SlowTime,
    Rally,
    EnchanceWeapon,
    SpawnHazard,
    Etherealize,
    Banish,
    SpawnScriptedRef,
    Disguise,
    GrabActor,
    VampireLord
  };
  static_assert(static_cast<std::underlying_type_t<EffectType>>(
                  EffectType::VampireLord) == 46);

  enum class Flags : uint32_t
  {
    Hostile = 0x00000001,
    Recover = 0x00000002,
    Detrimental = 0x00000004,
    SnapToNavmesh = 0x00000008,
    NoHitEvent = 0x00000010,
    DispelEffects = 0x00000100,
    NoDuration = 0x00000200,
    NoMagnitude = 0x00000400,
    NoArea = 0x00000800,
    FXPersist = 0x00001000,
    GoryVisual = 0x00004000,
    HideInUI = 0x00008000,
    NoRecast = 0x00020000,
    PowerAffectsMagnitude = 0x00200000,
    PowerAffectsDuration = 0x00400000,
    Painless = 0x04000000,
    NoHitEffect = 0x08000000,
    NoDeathDispel = 0x10000000
  };

  struct DATA
  {
    // primary actor value
    Flags flags;
    ActorValue primaryAV = espm::ActorValue::None;
    EffectType effectType;
    // THORNSWOOD (Thornswood #10528). What a Dual Value Modifier changes
    // beside its primary value, and how much of it for each point of that
    // one: a frost enchantment takes 2 stamina for each health. DATA at 0x58
    // and 0x3C.
    ActorValue secondAV = espm::ActorValue::None;
    float secondAVWeight = 0.f;
    // THORNSWOOD PATCH (Thornswood #8416). The effect's school (Destruction
    // for Fire Damage) and the value that resists it (FireResist), None for
    // none. DATA at 0x0C and 0x10.
    ActorValue magicSkill = espm::ActorValue::None;
    ActorValue resistValue = espm::ActorValue::None;
    // Thornswood #10535. What one point of the effect for ten seconds costs
    // to cast (DATA at 0x04).
    float baseCost = 0.f;

    [[nodiscard]] inline bool IsFlagSet(Flags flag) const
    {
      return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(flag)) ==
        static_cast<uint32_t>(flag);
    }
  };

  struct Data
  {
    DATA data{};
    uint32_t associatedFormId = 0;
    // THORNSWOOD (Thornswood #9672). The perk the effect gives its target
    // while it lasts (DATA at 0x88), by the plugin's own form id, or 0.
    // Odin's Ondusi's Opening and Unhinging open a lock through the Activate
    // entry of the perk their effect gives.
    uint32_t perkToApply = 0;
    // Thornswood #9889: what carries the effect to its target (DATA at
    // 0x48), by the plugin's own form id, or 0.
    uint32_t projectile = 0;
    // Thornswood #9919: what goes off where it lands (DATA at 0x4C), the
    // same way.
    uint32_t explosion = 0;
    // THORNSWOOD (Thornswood #9889). The effect's own conditions, asked of
    // whoever it lands on besides those its spell lists beside it. False in
    // validConditions: one of them is too short to read.
    std::vector<ConditionRecord> conditions;
    bool validConditions = true;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(MGEF) == sizeof(RecordHeader));

}

#pragma pack(pop)
