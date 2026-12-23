#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

class SLGM final : public RecordHeader
{
public:
  static constexpr auto kType = "SLGM";

  struct Data
  {
    float weight = 0.f;
    // THORNSWOOD (Thornswood #9919). Souls are 0 (none), 1 (petty) to 5
    // (grand): the one the gem comes with (SOUL) and the largest it holds
    // (SLCP). NAM0: the gem it becomes when a soul fills it, by the plugin's
    // own form id, or 0 for one that stays itself with the soul in it (all
    // but the grand and the black gem).
    uint8_t soul = 0;
    uint8_t capacity = 0;
    uint32_t filled = 0;
  };

  // Black soul gems and the Black Star: the record flag that lets a gem hold
  // the soul of a person of any race, NPCs included.
  static constexpr uint32_t kCanHoldNpcSoul = 0x20000;

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(SLGM) == sizeof(RecordHeader));

}

#pragma pack(pop)
