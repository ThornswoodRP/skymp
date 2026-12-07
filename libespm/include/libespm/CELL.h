#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class CELL final : public RecordHeader
{
public:
  static constexpr auto kType = "CELL";

  enum Flags
  {
    Interior = 0x0001,
    HasWater = 0x0002,
    NotCantTravelFromHere = 0x0004,
    NoLODWater = 0x0008,
    PublicArea = 0x0020,
    HandChanged = 0x0040,
    SnowSky = 0x0080,
    UseSkyLighting = 0x0100
  };

  struct Data
  {
    uint16_t flags = 0;

    // THORNSWOOD (Thornswood #8375). XLCN, the cell's location (raw plugin
    // id, 0 when absent), and XCLC, an exterior cell's grid position.
    uint32_t locationId = 0;
    bool hasGrid = false;
    int32_t gridX = 0;
    int32_t gridY = 0;
  };

  Data GetData(CompressedFieldsCache& cache) const noexcept;
};

}

#pragma pack(pop)
