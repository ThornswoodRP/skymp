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
    // THORNSWOOD (Thornswood #8376, #8375). XLCN, the location the cell is
    // in, or 0: what GetInCurrentLoc, GetIsEditorLocation and a quest
    // alias's location fills read. Many wilderness cells have none.
    uint32_t locationId = 0;
    // XCLC, an exterior cell's grid position in its worldspace.
    bool hasGrid = false;
    int32_t gridX = 0;
    int32_t gridY = 0;
  };

  Data GetData(CompressedFieldsCache& cache) const noexcept;
};

}

#pragma pack(pop)
