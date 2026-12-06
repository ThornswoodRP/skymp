#include "libespm/LookupResult.h"

namespace espm {

LookupResult::LookupResult(const CombineBrowser* parent_,
                           const RecordHeader* rec_, uint16_t fileIdx_)
  : BrowserInfo(parent_, fileIdx_)
  , rec(rec_)
{
}

std::vector<uint32_t> LookupResult::GetGlobalKeywordIds(
  CompressedFieldsCache& compressedFieldsCache) const
{
  std::vector<uint32_t> res;
  if (!rec) {
    return res;
  }
  for (uint32_t rawId : rec->GetKeywordIds(compressedFieldsCache)) {
    res.push_back(ToGlobalId(rawId));
  }
  return res;
}

}
