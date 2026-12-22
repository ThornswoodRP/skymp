#pragma once
#include "RecordHeader.h"
#include <array>
#include <set>
#include <string>
#include <vector>

#pragma pack(push, 1)

namespace espm {

class RACE final : public RecordHeader
{
public:
  static constexpr auto kType = "RACE";

  enum Flags : uint32_t
  {
    kPlayable = 0x00000001,
    kFaceGenHead = 0x00000002,
    kChild = 0x00000004,
    kTiltFrontBack = 0x00000008,
    kTiltLeftRight = 0x00000010,
    kNoShadow = 0x00000020,
    kSwims = 0x00000040,
    kFlies = 0x00000080,
    kWalks = 0x00000100,
    kImmobile = 0x00000200,
    kNotPushable = 0x00000400,
    kNoCombatInWater = 0x00000800,
    kNoRotatingToHeadTrack = 0x00001000,
    kDontShowBloodSpray = 0x00002000,
    kDontShowBloodDecal = 0x00004000,
    kUsesHeadTrackAnims = 0x00008000,
    kSpellsAlignWMagicNode = 0x00010000,
    kUseWorldRaycastsForFootIK = 0x00020000,
    kAllowRagdollCollision = 0x00040000,
    kRegenHPInCombat = 0x00080000,
    kCantOpenDoors = 0x00100000,
    kAllowPCDialogue = 0x00200000,
    kNoKnockdowns = 0x00400000,
    kAllowPickpocket = 0x00800000,
    kAlwaysUseProxyController = 0x01000000,
    kDontShowWeaponBlood = 0x02000000,
    kOverlayHeadPartList = 0x04000000,
    kOverrideHeadPartList = 0x08000000,
    kCanPickupItems = 0x10000000,
    kAllowMultipleMembraneShaders = 0x20000000,
    kCanDualWield = 0x40000000,
    kAvoidsRoads = 0x80000000
  };

  struct Data
  {
    uint32_t flags = 0;
    float startingHealth = 0.f;
    float startingMagicka = 0.f;
    float startingStamina = 0.f;
    float healRegen = 0.f;
    float magickaRegen = 0.f;
    float staminaRegen = 0.f;
    float unarmedDamage = 0.f;
    float unarmedReach = 0.f;

    std::set<uint32_t> spells = {};

    // The race's attacks (ATKD then ATKE, Thornswood #6720): the event its
    // behavior plays for each, and that attack's ATKD flags.
    enum AttackFlags : uint32_t
    {
      kAttackIgnoreWeapon = 0x01,
      kAttackBash = 0x02,
      kAttackPower = 0x04,
      kAttackLeft = 0x08,
      kAttackRotating = 0x10
    };
    struct Attack
    {
      uint32_t flags = 0;
      std::string event;
      // THORNSWOOD (Thornswood #9063). ATKD's first float: what a blow
      // struck with this attack is multiplied by (Skyrim.esm NordRace:
      // attackStart 1, the power attacks 2, attackPowerStartDualWield 1.5,
      // bashStart 0.5, bashPowerStart 1.5).
      float damageMult = 1.f;
      // THORNSWOOD (Thornswood #9089). ATKD's attack type, a keyword
      // (NordRace: attackPowerStartInPlace PowerAttackTypeStanding,
      // attackPowerStartForward PowerAttackTypeForward), which the
      // condition IsAttackType asks for; 0 for none. As stored, a form id
      // local to the record's file; ActorCombatValues::RaceAttacks gives it
      // as a global id.
      uint32_t attackType = 0;
    };
    std::vector<Attack> attacks = {};
    // ATKR, as stored: the race whose attacks this one uses. A form id local
    // to the record's file.
    uint32_t attackRace = 0;

    // THORNSWOOD (Thornswood #7312). WKMV and RNMV, as stored: the movement
    // types (MOVT) the race walks and runs with, form ids local to the
    // record's file; 0 when the race names none, and the game then uses the
    // Default Object Manager's (DOBJ DMWL and DMRN). Of Skyrim.esm's 99
    // races 42 name them; every playable race, wolves and trolls leave them
    // to the defaults.
    uint32_t walkMovementType = 0;
    uint32_t runMovementType = 0;

    // THORNSWOOD (Thornswood #8432). DATA's first 14 bytes: the seven skills
    // the race starts higher in, each an actor value index (signed, -1 for
    // none) and how many points (Nord: Two-Handed 10, One-Handed, Block,
    // Smithing, Light Armor and Speech 5 each).
    struct SkillBoost
    {
      int8_t actorValue = -1;
      uint8_t boost = 0;
    };
    std::array<SkillBoost, 7> skillBoosts = {};

    // THORNSWOOD (Thornswood #9063). DATA's heights, male then female: how
    // tall the race stands, which the game's reach is multiplied by
    // (Skyrim.esm: NordRace 1.03 and 1.03, HighElfRace 1.08 and 1.08,
    // BretonRace 1 and 0.95).
    float maleHeight = 1.f;
    float femaleHeight = 1.f;

    // THORNSWOOD (Thornswood #8986). The behaviour graphs, male then female:
    // the MODL after NAM3's MNAM and after its FNAM, a project file under
    // meshes (Skyrim.esm: FrostbiteSpiderRace both
    // Actors\FrostbiteSpider\FrostbiteSpiderProject.hkx, NordRace
    // Actors\Character\DefaultMale.hkx and DefaultFemale.hkx). Read on the
    // box on 22 Dec 2026. Empty when the race names none.
    std::string maleBehaviorGraph;
    std::string femaleBehaviorGraph;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(RACE) == sizeof(RecordHeader));

}

#pragma pack(pop)
