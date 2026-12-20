#include "HeavyArmourSwimming.h"
#include "MpActor.h"
#include "SpSnippet.h"
#include "WorldState.h"
#include "WorldWater.h"
#include "libespm/ARMO.h"
#include "libespm/Convert.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <nlohmann/json.hpp>

bool HeavyArmourSwimming::IsDeepWaterForUntrained(MpActor& actor,
  uint32_t cellOrWorld, const NiPoint3& pos)
{
  if (!actor.IsCreatedAsPlayer() || actor.IsGodMode() || actor.IsDead() ||
      actor.IsDisabled() || actor.HasSkillUnlock("swim")) return false;
  const auto state = nlohmann::json::parse(
    actor.GetDynamicFields().GetValueDump("thornswoodCharacter"), nullptr, false);
  if (!state.is_object() || !state.contains("swimPolicy") || state["swimPolicy"] != 1) return false;
  auto* world = actor.GetParent();
  const auto depth = world ? world->WaterDepth(cellOrWorld, pos) : std::nullopt;
  return depth && *depth >= WorldWater::kSwimmingDepth;
}

std::vector<uint32_t> HeavyArmourSwimming::UnwearHeavyArmour(
  WorldState& world, Inventory& equipment)
{
  std::vector<uint32_t> removed;
  if (!world.HasEspm()) return removed;
  for (auto& entry : equipment.entries) {
    if (entry.GetWorn() == Inventory::Worn::None) continue;
    const auto armour = espm::Convert<espm::ARMO>(
      world.GetEspm().GetBrowser().LookupById(entry.baseId).rec);
    if (!armour) continue;
    try {
      const auto data = armour->GetData(world.GetEspmCache());
      if (data.bod2.present ? data.bod2.skill != 1 :
          !data.bodt.present || data.bodt.skill != 1) continue;
      entry.SetWorn(Inventory::Worn::None);
      if (std::find(removed.begin(), removed.end(), entry.baseId) == removed.end()) {
        removed.push_back(entry.baseId);
      }
    } catch (const std::exception&) {
      // A malformed equipment record has no established armour class.
    }
  }
  return removed;
}

void HeavyArmourSwimming::Notify(MpActor& actor)
{
  std::vector<std::optional<std::variant<bool, double, std::string, SpSnippetObjectArgument>>> args;
  args.emplace_back(std::string("Heavy armour must come off before swimming. Learn the swimming skill to keep it on."));
  SpSnippet("Debug", "Notification", args).Execute(&actor, SpSnippetMode::kNoReturnResult);
}

void HeavyArmourSwimming::Reconcile(MpActor& actor, uint32_t cellOrWorld,
                                   const NiPoint3& pos)
{
  if (!IsDeepWaterForUntrained(actor, cellOrWorld, pos)) return;
  auto next = actor.GetEquipment();
  const auto removed = UnwearHeavyArmour(*actor.GetParent(), next.inv);
  if (removed.empty()) return;
  // Equipment only. Never destroy or transfer a piece, and never stop the
  // character moving while underwater (including after teleport/reconnect).
  try { actor.ReplaceEquipment(std::move(next)); }
  catch (const std::exception& error) {
    spdlog::warn("Swimming equipment reconciliation: {}", error.what());
  }
  for (const auto id : removed) {
    SpSnippetObjectArgument itemArg;
    itemArg.formId = id;
    itemArg.type = "Form";
    std::vector<std::optional<std::variant<bool, double, std::string, SpSnippetObjectArgument>>> args;
    args.emplace_back(itemArg);
    args.emplace_back(false);
    args.emplace_back(true);
    SpSnippet("Actor", "UnequipItem", args, actor.GetFormId())
      .Execute(&actor, SpSnippetMode::kNoReturnResult);
  }
  Notify(actor);
}
