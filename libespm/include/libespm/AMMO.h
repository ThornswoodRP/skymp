#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class AMMO final : public RecordHeader
{
public:
  static constexpr auto kType = "AMMO";

  struct Data
  {
    float weight;
    // THORNSWOOD (Thornswood #8582). The projectile it flies as and the
    // damage it adds to the bow's (DATA, SSE layout).
    uint32_t projectile = 0;
    float damage = 0.f;
    // THORNSWOOD (Thornswood #10192). Whether a crossbow shoots it; a bow
    // shoots the rest (DATA flags at 0x4, 0x4 set is "Non-Bolt").
    bool isBolt = false;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(AMMO) == sizeof(RecordHeader));

}

#pragma pack(pop)
