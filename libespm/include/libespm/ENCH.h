#pragma once
#include "Effects.h"
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class ENCH final : public RecordHeader
{
public:
  static constexpr auto kType = "ENCH";

  struct Data
  {
    std::vector<Effects::Effect> effects;
  };

  // THORNSWOOD PATCH (Thornswood #8378). Not noexcept: a bad effect list
  // throws, and a throw out of a noexcept function ended the server.
  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};
static_assert(sizeof(ENCH) == sizeof(RecordHeader));

}

#pragma pack(pop)
