#pragma once
#include "CTDA.h"
#include "RecordHeader.h"
#include <cstdint>
#include <vector>

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #8432). A perk's entry point effects, which is what
// changes a blow or a spell: each is PRKE (type 2, its rank and priority),
// DATA (the entry point, the function and the number of condition tabs),
// the tabs (PRKC, each followed by its CTDA conditions with their CIS1 and
// CIS2), EPFT (what the function's data is), EPFD (the data) and PRKF. The
// perk's own CTDA before the first PRKE are what it takes to pick it, not
// when it works, and are not read. Quest stage and ability effects (PRKE
// types 0 and 1) are not read either.
class PERK final : public RecordHeader
{
public:
  static constexpr auto kType = "PERK";

  struct EntryPointEffect
  {
    uint8_t rank = 0;
    uint8_t priority = 0;
    uint8_t entryPoint = 0;
    uint8_t function = 0;
    // The conditions of each tab, by tab index.
    std::vector<std::vector<ConditionRecord>> tabs;
    // EPFT: 1 one float, 2 an actor value and a float, others are not
    // numbers.
    uint8_t dataType = 0;
    // EPFD as floats, when EPFT is 1 or 2.
    std::vector<float> values;
  };

  struct Data
  {
    std::vector<EntryPointEffect> entryPoints;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(PERK) == sizeof(RecordHeader));

}

#pragma pack(pop)
