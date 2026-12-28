#pragma once
#include "ActorValue.h"
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class WEAP final : public RecordHeader
{
public:
  static constexpr auto kType = "WEAP";

  struct WeapData
  {
    int32_t value = 0;
    float weight = 0.f;
    int16_t damage = 0;
  };

  static_assert(sizeof(WeapData) == 10);

  enum class AnimType : uint8_t
  {
    Other = 0,
    OneHandSword = 1,
    OneHandDagger = 2,
    OneHandAxe = 3,
    OneHandMace = 4,
    TwoHandSword = 5,
    TwoHandAxe = 6,
    Bow = 7,
    Staff = 8,
    Crossbow = 9
  };
  static_assert(sizeof(AnimType) == 1);

  struct DNAM
  {
    AnimType animType = AnimType::Other;
    uint8_t unknown01 = 0;
    uint16_t unknown02 = 0;
    float speed = 0.f;
    float reach = 0.f;
    // 0C: flags, etc
  };
  static_assert(sizeof(DNAM) == 0x0c);

  struct Data
  {
    const WeapData* weapData = nullptr;
    const DNAM* weapDNAM = nullptr;
    // THORNSWOOD PATCH (Thornswood #4579). The enchantment the record itself
    // carries (EITM), as ARMO::Data has it: a form id in this file's
    // numbering, 0 for none.
    uint32_t enchantmentFormId = 0;
    // THORNSWOOD (Thornswood #10528). The charge a full one holds (EAMT).
    uint16_t enchantmentCharge = 0;
    // THORNSWOOD (Thornswood #9089). The value that resists the weapon's
    // damage (DNAM at 0x58), None for a weapon nothing resists.
    ActorValue resist = ActorValue::None;
    // THORNSWOOD (Thornswood #9089). A critical hit with it (CRDT): the
    // damage it adds, and what the striker's chance is multiplied by.
    uint16_t criticalDamage = 0;
    float criticalChanceMult = 1.f;
    // THORNSWOOD (Thornswood #10192). How far off an NPC fights with it when
    // it shoots (DNAM at 0x20), 0 when the record leaves it open.
    float rangeMax = 0.f;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(WEAP) == sizeof(RecordHeader));

}

#pragma pack(pop)
