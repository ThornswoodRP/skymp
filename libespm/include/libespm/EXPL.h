#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #8582). An explosion: what it hits, how hard and
// what it leaves behind. Form ids are as the record holds them.
class EXPL final : public RecordHeader
{
public:
  static constexpr auto kType = "EXPL";

  enum Flags : uint32_t
  {
    AlwaysUsesWorldOrientation = 0x2,
    KnockDownAlways = 0x4,
    KnockDownByFormula = 0x8,
    IgnoreLosCheck = 0x10,
    PushExplosionSourceRefOnly = 0x20,
    IgnoreImageSpaceSwap = 0x40,
    Chain = 0x80,
    NoControllerVibration = 0x100
  };

  struct Data
  {
    const char* editorId = "";
    // EITM: the enchantment whose effects land on whatever it hits.
    uint32_t enchantment = 0;
    uint32_t light = 0;
    uint32_t impactDataSet = 0;
    // What it places where it went off (a hazard such as burning oil).
    uint32_t placedObject = 0;
    uint32_t spawnProjectile = 0;
    float force = 0.f;
    float damage = 0.f;
    float radius = 0.f;
    float imageSpaceRadius = 0.f;
    float verticalOffsetMult = 0.f;
    uint32_t flags = 0;
    uint32_t dataSize = 0;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(EXPL) == sizeof(RecordHeader));

}

#pragma pack(pop)
