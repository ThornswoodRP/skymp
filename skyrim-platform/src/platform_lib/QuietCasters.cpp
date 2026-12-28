#include "QuietCasters.h"

// THORNSWOOD PATCH (Thornswood #9823). See QuietCasters.h.

QuietCasters& QuietCasters::GetSingleton()
{
  static QuietCasters instance;
  return instance;
}

void QuietCasters::Set(uint32_t formId, bool quiet)
{
  std::lock_guard l(m);
  if (quiet) {
    formIds.insert(formId);
  } else {
    formIds.erase(formId);
  }
  count = formIds.size();
}

bool QuietCasters::Has(uint32_t formId) const
{
  if (count == 0) {
    return false;
  }
  std::lock_guard l(m);
  return formIds.count(formId) > 0;
}

size_t QuietCasters::Size() const
{
  std::lock_guard l(m);
  return formIds.size();
}
