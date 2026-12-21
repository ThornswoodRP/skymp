#pragma once
#include "RecordHeader.h"
#include "ScriptData.h"
#include <string>

#pragma pack(push, 1)

namespace espm {

class ACTI final : public RecordHeader
{
public:
  static constexpr auto kType = "ACTI";

  struct Data
  {
    ScriptData scriptData;
    // THORNSWOOD (Thornswood #8991). MODL, the model under meshes\ the
    // game draws the activator with, empty when it has none. Its trigger
    // volume, when it carries one, is collision inside this model.
    std::string model;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(ACTI) == sizeof(RecordHeader));

}

#pragma pack(pop)
