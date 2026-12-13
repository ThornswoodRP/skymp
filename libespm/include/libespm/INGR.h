#pragma once
#include "Effects.h"
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class INGR final : public RecordHeader
{
public:
  static constexpr auto kType = "INGR";

  struct ItemData
  {
    uint32_t value;
    float weight;
  };

  struct Data
  {
    ItemData itemData;
    std::vector<Effects::Effect> effects;
  };

  // THORNSWOOD PATCH (Thornswood #8378). Not noexcept: a bad effect list
  // throws, and a throw out of a noexcept function ended the server.
  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(INGR) == sizeof(RecordHeader));

}

#pragma pack(pop)
