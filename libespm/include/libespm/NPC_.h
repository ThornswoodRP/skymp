#pragma once
#include "CONT.h"
#include "ObjectBounds.h"
#include "RecordHeader.h"
#include <array>
#include <set>

#pragma pack(push, 1)

namespace espm {

class NPC_ final : public RecordHeader
{
public:
  static constexpr auto kType = "NPC_";

  struct Faction
  {
    uint32_t formId = 0;
    int8_t rank = 0;
  };

  enum TemplateFlags : uint16_t
  {
    // (Destructible Object; Traits tab, including race, gender, height,
    // weight, voice type, death item; Sounds tab; Animation tab; Character Gen
    // tabs)
    UseTraits = 0x01,
    // (Stats tab, including level, autocalc, skills, health/magicka/stamina,
    // speed, bleedout, class)
    UseStats = 0x02,
    // (both factions and assigned crime faction)
    UseFactions = 0x04,
    // (both spells and perks)
    UseSpelllist = 0x08,
    // (AI Data tab, including aggression/confidence/morality, combat style and
    // gift filter)
    UseAIData = 0x10,
    // (only the basic Packages listed on the AI Packages tab; rest of tab
    // controlled by Def Pack List)
    UseAIPackages = 0x20,
    // Unused?
    Unused = 0x40,
    // (including name and short name, and flags for Essential, Protected,
    // Respawn, Summonable, Simple Actor, and Doesn't affect stealth meter)
    UseBaseData = 0x80,
    // (Inventory tab, including all outfits and geared-up item -- but not
    // death item)
    UseInventory = 0x100,
    // Scripts
    UseScript = 0x200,
    // (the dropdown-selected package lists on the AI Packages tab)
    UseDefPackList = 0x400,
    // (Attack Data tab, including override from behavior graph race, events,
    // and data)
    UseAttackData = 0x800,
    // Keywords
    UseKeywords = 0x1000
  };

  struct Data
  {
    uint32_t defaultOutfitId = 0;
    uint32_t sleepOutfitId = 0;

    std::set<uint32_t> spells = {};

    std::vector<CONT::ContainerObject> objects;
    std::vector<Faction> factions;

    bool isEssential = false;
    bool isUnique = false;
    bool isProtected = false;

    uint32_t race = 0;
    int16_t healthOffset = 0;
    int16_t magickaOffset = 0;
    int16_t staminaOffset = 0;
    ObjectBounds objectBounds = {};
    uint32_t baseTemplate = 0;
    uint16_t templateDataFlags = 0;
    uint32_t deathItem = 0;

    // THORNSWOOD (Thornswood #9063). ACBS's Female flag (0x1), and NAM6,
    // the record's own height (1 when it has none), which the game's reach
    // is multiplied by with its race's height for that sex.
    bool isFemale = false;
    float height = 1.f;

    // THORNSWOOD (Thornswood #8432). ACBS: Auto-calc stats (0x10) and PC
    // Level Mult (0x80), the level (a thousandth of the multiplier when PC
    // Level Mult is set) and the calc range.
    bool autoCalcStats = false;
    bool pcLevelMult = false;
    uint16_t level = 0;
    uint16_t calcMinLevel = 0;
    uint16_t calcMaxLevel = 0;

    // DNAM: the eighteen skills, One-Handed (actor value 6) to Enchanting
    // (23) in actor value order, and the offset added to each. The
    // Creation Kit writes the values for every record, worked out at the
    // record's level when its stats are auto-calculated (Skyrim.esm: all
    // 5120 NPC_ records hold them).
    static constexpr size_t kSkillCount = 18;
    static constexpr int32_t kFirstSkill = 6;
    bool hasSkills = false;
    std::array<uint8_t, kSkillCount> skillValues = {};
    std::array<uint8_t, kSkillCount> skillOffsets = {};

    // The rest of DNAM: the health, magicka and stamina the Creation Kit
    // worked out for the record at its level. Below 0 for an animal whose
    // race starts with less than the record takes off (EncChicken: magicka
    // -25), which the game reads as none.
    bool hasWorkedOutValues = false;
    int16_t workedOutHealth = 0;
    int16_t workedOutMagicka = 0;
    int16_t workedOutStamina = 0;

    // PRKR: the perks the record gives, form ids local to the record's file,
    // with their rank.
    struct Perk
    {
      uint32_t formId = 0;
      uint8_t rank = 0;
    };
    std::vector<Perk> perks;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};
static_assert(sizeof(NPC_) == sizeof(RecordHeader));

}

#pragma pack(pop)
