#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #9889). A projectile: how fast it flies and how far
// (DATA at 0x08 and 0x0C), so how long after its cast a spell can still land.
class PROJ final : public RecordHeader
{
public:
  static constexpr auto kType = "PROJ";

  struct Data
  {
    float speed = 0.f;
    float range = 0.f;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(PROJ) == sizeof(RecordHeader));

}

#pragma pack(pop)
