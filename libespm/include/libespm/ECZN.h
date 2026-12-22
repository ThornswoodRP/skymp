#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #8493). An encounter zone: the levels a dungeon's
// enemies and traps may have.
class ECZN final : public RecordHeader
{
public:
  static constexpr auto kType = "ECZN";

  struct Data
  {
    int8_t minLevel = 0;
    // 0: no highest level.
    int8_t maxLevel = 0;
  };

  Data GetData(CompressedFieldsCache& cache) const noexcept;
};

static_assert(sizeof(ECZN) == sizeof(RecordHeader));

}

#pragma pack(pop)
