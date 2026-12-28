#include "FallDamageEvent.h"
#include <nlohmann/json.hpp>

const char* FallDamageEvent::GetName() const
{
  return "onFallDamage";
}

std::string FallDamageEvent::GetArgumentsJsonArray() const
{
  return nlohmann::json::array({ actorId, loss }).dump();
}
