#include "HookFilter.h"
#include <cstring>

bool HookFilter::Matches(uint32_t selfId, const std::string& eventName) const
{
  if (minSelfId.has_value() && selfId < minSelfId.value()) {
    return false;
  }
  if (maxSelfId.has_value() && selfId > maxSelfId.value()) {
    return false;
  }
  if (pattern.has_value()) {
    switch (pattern->type) {
      case HookPatternType::Exact:
        return eventName == pattern->str;
      case HookPatternType::StartsWith:
        return eventName.size() >= pattern->str.size() &&
          !memcmp(eventName.data(), pattern->str.data(), pattern->str.size());
      case HookPatternType::EndsWith:
        return eventName.size() >= pattern->str.size() &&
          !memcmp(eventName.data() + (eventName.size() - pattern->str.size()),
                  pattern->str.data(), pattern->str.size());
    }
  }
  return true;
}
