#pragma once
#include <cstdint>
#include <optional>

#pragma pack(push, 1)

namespace espm {

struct ObjectBounds
{
  int16_t pos1[3] = { 0, 0, 0 };
  int16_t pos2[3] = { 0, 0, 0 };
};

static_assert(sizeof(ObjectBounds) == 12);

}

#pragma pack(pop)

namespace espm {

class RecordHeader;
class CompressedFieldsCache;

// THORNSWOOD (Thornswood #8582). A base record's object bounds (OBND), the
// box its model fills around its reference's position, or nothing when the
// record has none. An explosion reaches what its sphere touches, so a wide
// oil pool is reached at its edge, not only at its middle.
std::optional<ObjectBounds> GetObjectBounds(
  const RecordHeader* rec, CompressedFieldsCache& compressedFieldsCache);

}
