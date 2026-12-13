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
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(AMMO) == sizeof(RecordHeader));

}

#pragma pack(pop)
