#pragma once
#include "RecordHeader.h"
#include "SPEL.h"

#pragma pack(push, 1)

namespace espm {

class SCRL final : public RecordHeader
{
public:
  static constexpr auto kType = "SCRL";

private:
  struct DATA
  {
    float weight;
  };

public:
  struct Data
  {
    DATA data;
    // Thornswood #10537. As a spell's, and its effects are read as a
    // spell's too (SPEL::ReadEffects).
    const SPEL::SPITData* spellItem = nullptr;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};

static_assert(sizeof(SCRL) == sizeof(RecordHeader));

}

#pragma pack(pop)
