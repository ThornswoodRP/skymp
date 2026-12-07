#pragma once
#include "BrowserInfo.h"
#include "Effects.h"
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

  // THORNSWOOD PATCH (Thornswood #8378). The record's effect list (EFID and
  // EFIT: ALCH, INGR, ENCH, SPEL, SCRL) with each magic effect by its global
  // id, as LookupById and the server's active effects name it. EFID names
  // the effect by the record's own plugin's master list, as KWDA does, so a
  // plugin's own magic effect read raw was looked up as another record or
  // none, and a master's at an index the load order may not give it. Throws
  // on a bad effect list; empty for an empty LookupResult.
  std::vector<Effects::Effect> GetGlobalEffects(
    CompressedFieldsCache& compressedFieldsCache) const;

  const RecordHeader* const rec = nullptr;
};

}
