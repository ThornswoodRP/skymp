#pragma once
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string_view>

// Unknown gates stay unsupported; missing/malformed profession state is locked.
std::optional<float> ProfessionCraftingGateValue(
  std::string_view editorId, const nlohmann::json& professions);
