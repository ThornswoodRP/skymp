#include "GlobalVariables.h"

#include "WorldState.h"
#include "libespm/Convert.h"
#include "libespm/GLOB.h"

GlobalVariables::GlobalVariables(WorldState& worldState_)
  : worldState(worldState_)
{
}

std::optional<float> GlobalVariables::Get(uint32_t globalId)
{
  auto it = values.find(globalId);
  if (it != values.end()) {
    return it->second;
  }
  auto value = RecordValue(globalId);
  if (value) {
    values[globalId] = *value;
  }
  return value;
}

bool GlobalVariables::Set(uint32_t globalId, float value)
{
  if (!values.count(globalId) && !RecordValue(globalId)) {
    return false;
  }
  values[globalId] = value;
  return true;
}

std::optional<float> GlobalVariables::RecordValue(uint32_t globalId) const
{
  if (!worldState.HasEspm()) {
    return std::nullopt;
  }
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(globalId);
  auto glob = espm::Convert<espm::GLOB>(lookup.rec);
  if (!glob) {
    return std::nullopt;
  }
  return glob->GetData(worldState.GetEspmCache()).value;
}
