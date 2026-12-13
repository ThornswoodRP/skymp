#pragma once
#include "Effects.h"
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class ALCH final : public RecordHeader
{
public:
  static constexpr auto kType = "ALCH";

  struct Data
  {
    std::vector<Effects::Effect> effects;
    float weight = 0.f;
    bool isFood = false;
    bool isPoison = false;
  };

  // THORNSWOOD PATCH (Thornswood #8378). Not noexcept: a bad effect list
  // throws, and a throw out of a noexcept function ended the server.
  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(ALCH) == sizeof(RecordHeader));

}

#pragma pack(pop)
