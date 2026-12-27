#pragma once
#include "Property.h"
#include <set>

#pragma pack(push, 1)

namespace espm {
struct Script
{
  // THORNSWOOD (Thornswood #8771). What a placed thing's record says of a
  // script its base carries: it keeps it (Inherited), or it has had it taken
  // off (InheritedAndRemoved).
  enum class Status : uint8_t
  {
    Local = 0,
    Inherited = 1,
    Removed = 2,
    InheritedAndRemoved = 3
  };

  bool IsRemoved() const noexcept
  {
    return (status & static_cast<uint8_t>(Status::Removed)) != 0;
  }

  std::string scriptName;
  uint8_t status = 0;
  std::set<Property> properties;
};

}

#pragma pack(pop)
