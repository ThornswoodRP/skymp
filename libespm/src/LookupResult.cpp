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

std::vector<Effects::Effect> LookupResult::GetGlobalEffects(
  CompressedFieldsCache& compressedFieldsCache) const
{
  if (!rec) {
    return {};
  }
  auto effects = Effects(rec).GetData(compressedFieldsCache).effects;
  for (auto& effect : effects) {
    // 0 names no effect; mapped, it would name the record's own plugin.
    if (effect.effectId) {
      effect.effectId = ToGlobalId(effect.effectId);
    }
  }
  return effects;
}
}
