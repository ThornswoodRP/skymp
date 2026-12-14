#pragma once
#include "RecordHeader.h"
#include <cstdint>
#include <vector>

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #9077). A collision layer (BGSCollisionLayer).
class COLL final : public espm::RecordHeader
{
public:
  static constexpr auto kType = "COLL";

  enum Flags : uint32_t
  {
    TriggerVolume = 0x1,
    Sensor = 0x2,
    NavmeshObstacle = 0x4
  };

  struct Data
  {
    // BNAM: the layer's number, as a reference's XTRI names it.
    uint32_t index = 0;
    // GNAM.
    uint32_t flags = 0;
    // CNAM: the layers it collides with, as form ids of this record's file.
    std::vector<uint32_t> collidesWith;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(COLL) == sizeof(espm::RecordHeader));

}

#pragma pack(pop)
