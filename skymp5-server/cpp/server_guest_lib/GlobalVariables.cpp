#include "GlobalVariables.h"

#include "GameClock.h"
#include "WorldState.h"
#include "libespm/Convert.h"
#include "libespm/GLOB.h"

GlobalVariables::GlobalVariables(WorldState& worldState_)
  : worldState(worldState_)
{
}

std::optional<float> GlobalVariables::Get(uint32_t globalId)
{
  // The calendar globals are the server's game clock (Thornswood #8449).
  double clockValue = 0;
  if (GameClock::GlobalValue(globalId, worldState.gameClock.Now(), clockValue)) {
    return static_cast<float>(clockValue);
  }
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
  // The clock is the real clock, as on the clients, where TimeService puts
  // the calendar back every two seconds: a script does not move it.
  double clockValue = 0;
  if (GameClock::GlobalValue(globalId, worldState.gameClock.Now(), clockValue)) {
    return false;
  }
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
