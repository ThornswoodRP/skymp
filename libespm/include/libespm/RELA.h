#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #8190). What two NPCs are to each other. DATA holds
// the parent's and the child's base form, then the level as a uint16, from 0
// (Lover) through 4 (Acquaintance) to 8 (Archnemesis).
class RELA final : public RecordHeader
{
public:
  static constexpr auto kType = "RELA";

  struct Data
  {
    // As the record's own file writes them
    uint32_t parentId = 0;
    uint32_t childId = 0;
    // As Actor.GetRelationshipRank numbers it: 4 Lover, 0 Acquaintance,
    // -4 Archnemesis
    int32_t rank = 0;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(RELA) == sizeof(RecordHeader));

}

#pragma pack(pop)
