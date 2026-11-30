#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #7312). A movement type: how fast an actor walks and
// runs while it uses it. SPED holds eleven floats, left, right, forward and
// back, each walking then running, then three turning rates; forward walk and
// forward run are the fifth and sixth (NPC_Default_MT: 80.1 and 370).
class MOVT final : public RecordHeader
{
public:
  static constexpr auto kType = "MOVT";

  struct Data
  {
    float forwardWalk = 0.f;
    float forwardRun = 0.f;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(MOVT) == sizeof(RecordHeader));

}

#pragma pack(pop)
