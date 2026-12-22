#pragma once
#include "Effects.h"
#include "RecordHeader.h"
#include "SPEL.h"

#pragma pack(push, 1)

namespace espm {

class ENCH final : public RecordHeader
{
public:
  static constexpr auto kType = "ENCH";

  // THORNSWOOD PATCH (Thornswood #9591). How the enchantment is cast (ENIT),
  // with the same values as a spell's SPIT. Older records end before the
  // worn restrictions, so only what every record has is here.
  struct ENITData
  {
    int32_t cost = 0;
    uint32_t flags = 0;
    SPEL::CastType castType = SPEL::CastType::ConstantEffect;
    int32_t chargeAmount = 0;
    SPEL::Delivery delivery = SPEL::Delivery::Self;
    uint32_t enchantType = 0;
    float chargeTime = 0.f;
    uint32_t baseEnchantment = 0;
  };
  static_assert(sizeof(ENITData) == 32);

  struct Data
  {
    const ENITData* enchantmentItem = nullptr;
    std::vector<Effects::Effect> effects;
  };

  // THORNSWOOD PATCH (Thornswood #8378). Not noexcept: a bad effect list
  // throws, and a throw out of a noexcept function ended the server.
  Data GetData(CompressedFieldsCache& compressedFieldsCache) const;
};
static_assert(sizeof(ENCH) == sizeof(RecordHeader));

}

#pragma pack(pop)
