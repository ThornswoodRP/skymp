#pragma once
#include "BrowserInfo.h"
#include "RecordHeader.h"
#include <vector>

namespace espm {

struct LookupResult : public BrowserInfo
{
  LookupResult() = default;
  LookupResult(const CombineBrowser* parent_, const RecordHeader* rec_,
               uint16_t fileIdx_);

  // THORNSWOOD PATCH (Thornswood #8116). The record's keywords by global
  // id, the ids LookupById and every condition, recipe and setting compare
  // with. RecordHeader::GetKeywordIds gives the KWDA as the record holds it,
  // each keyword by its own plugin's master list, and a caller that forgot
  // to map it read a plugin's own keyword as another record or none: the
  // crafting bench (#8097), a swing's stamina and the damage formula's
  // keywords (#8116). Empty for an empty LookupResult.
  std::vector<uint32_t> GetGlobalKeywordIds(
    CompressedFieldsCache& compressedFieldsCache) const;

  const RecordHeader* const rec = nullptr;
};

}
