#include "ProfessionCraftingGates.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <iterator>

namespace {
struct Gate { std::string_view editorId; const char* profession; const char* perk; };
// Example global IDs. Match these to your plugin and server perk IDs.
constexpr Gate kGates[] = {
  {"RecipeGV_ExampleSmith", "blacksmith", "example_smith"},
  {"RecipeGV_ExampleTailor", "tailor", "example_tailor"},
  {"RecipeGV_ExampleCook", "cooking", "example_cook"},
  {"RecipeGV_ExampleAlchemy", "alchemist", "example_alchemy"},
};
}

std::optional<float> ProfessionCraftingGateValue(
  std::string_view editorId, const nlohmann::json& professions)
{
  if (editorId == "RecipeGV_ExampleHidden") return 0.f;
  const auto gate = std::find_if(std::begin(kGates), std::end(kGates),
    [&](const Gate& value) { return value.editorId == editorId; });
  if (gate == std::end(kGates)) return std::nullopt;
  if (!professions.is_object()) return 0.f;
  const auto state = professions.find(gate->profession);
  if (state == professions.end() || !state->is_object()) return 0.f;
  const auto unlocked = state->find("unlockedPerks");
  if (unlocked == state->end() || !unlocked->is_array()) return 0.f;
  return std::any_of(unlocked->begin(), unlocked->end(), [&](const auto& perk) {
    return perk.is_string() && perk == gate->perk;
  }) ? 1.f : 0.f;
}
