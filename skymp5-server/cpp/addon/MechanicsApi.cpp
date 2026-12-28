/*
  THORNSWOOD: THE SERVER MECHANICS PACKAGE'S SERVER NATIVES.

  The package Patrick bought on 14 Dec 2026 ("SkyMP Server Mechanics") ships
  the native half of its admin panels and dungeons as excerpts to merge into
  a host's ScampServer (integration/Damage-ScampServer.cpp.txt,
  Dungeon-ScampServer.cpp.txt, Furniture-ScampServer.cpp.txt and the
  addendum's Persistence-ScampServer.cpp.txt). These are those methods,
  adapted to this fork: the gamemode reaches each as mp.<name>.

    getPlayerBaseCatalog()             {global, races:[{id, desc, original, value, overrides}]}
    setPlayerBaseOverrides([{desc, value}])     replaces the whole set
    getPlayerBaseValues(actorId)       {original, value, effective overrides} or null
    getSpellDamageCatalog()            [{id, desc, editorId?, name?, original}]
    setSpellDamageOverrides([{id, value}])       replaces the whole set
    getEquipmentBaseCatalog()          [{id, desc, kind: WEAP|AMMO, editorId,
                                         name?, original}]
    setEquipmentBaseOverrides([{id, kind, value}])  replaces the whole set
    configureDungeonReward(refrId, commandJson)
                                       MpObjectReference::ConfigureDungeonReward
    setNpcCombatStats(actorId, statsJson | null)  MpActor::SetNpcCombatStats
                                       {healthMultiplier or health,
                                        damageMultiplier}
    setRisen(actorId, bool)            MpActor::SetRisen, Thornswood's own
    getPersistenceCapabilities()       what this build supports, see below
    beginPersistenceFence([formId...]) -> ticket
    pollPersistenceFence(ticket)       -> bool, throws once invalidated
    cancelPersistenceFence(ticket)

  The recipe editor's two (getCraftingEditorCatalog and
  setCraftingEditorOverrides) are in CraftingEditorApi.cpp.

  Every catalog is read from the plugins as they are loaded; nothing here
  writes a plugin. An override set is checked whole before any of it is
  used, so a bad row leaves the previous set in place.
*/
#include "ScampServer.h"

#include "FormDesc.h"
#include "MpActor.h"
#include "NapiHelper.h"
#include "PartOne.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/IterateFields.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <cstring>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace MechanicsApi {
constexpr uint32_t kDeletedRecordFlag = 0x20;
constexpr uint32_t kNonPlayableAmmoFlag = 0x4;
constexpr uint32_t kMaxOverrides = 20000;

// FULL as text, when the plugin holds it as text. A localized plugin holds
// a four byte string id there instead; the gamemode reads that one through
// getLocalizedString.
std::optional<std::string> FullNameOf(const espm::RecordHeader* rec,
                                      espm::CompressedFieldsCache& cache)
{
  std::optional<std::string> name;
  espm::IterateFields_(
    rec,
    [&](const char* field, uint32_t size, const char* data) {
      if (std::memcmp(field, "FULL", 4) == 0 && size > 4 &&
          data[size - 1] == '\0') {
        name = std::string(data, size - 1);
      }
    },
    cache);
  return name;
}

void SetCommonRow(Napi::Env env, Napi::Object& row, uint32_t id,
                  const espm::RecordHeader* rec, WorldState& world)
{
  auto& cache = world.GetEspmCache();
  row.Set("id", Napi::Number::New(env, id));
  row.Set("desc", FormDesc::FromFormId(id, world.espmFiles).ToString());
  if (const char* editorId = rec->GetEditorId(cache)) {
    row.Set("editorId", editorId);
  }
  if (auto name = FullNameOf(rec, cache)) {
    row.Set("name", Napi::String::New(env, *name));
  }
}
}
using namespace MechanicsApi;

namespace {
using AV = espm::ActorValue;
constexpr std::pair<const char*, AV> kPlayerBaseFields[] = {
  { "health", AV::Health }, { "stamina", AV::Stamina },
  { "magicka", AV::Magicka }, { "healRate", AV::HealRate },
  { "staminaRate", AV::StaminaRate }, { "magickaRate", AV::MagickaRate },
  { "carryWeight", AV::CarryWeight }, { "speedMult", AV::SpeedMult }
};

Napi::Object ValueRow(Napi::Env env, const ActorValues& values)
{
  auto row = Napi::Object::New(env);
  for (const auto& [name, av] : kPlayerBaseFields) {
    if (av == AV::CarryWeight || av == AV::SpeedMult) continue;
    row.Set(name, Napi::Number::New(env, values.GetValue(av)));
  }
  return row;
}

Napi::Object OverrideRow(Napi::Env env, const WorldState::PlayerBaseFields& fields)
{
  auto row = Napi::Object::New(env);
  for (const auto& [name, av] : kPlayerBaseFields) {
    if (const auto it = fields.find(av); it != fields.end()) {
      row.Set(name, Napi::Number::New(env, it->second));
    }
  }
  return row;
}

WorldState::PlayerBaseFields OptionsFor(const WorldState& world, uint32_t race)
{
  const auto& fields = world.GetPlayerBaseOverrides();
  const auto it = fields.find(race);
  return it == fields.end() ? WorldState::PlayerBaseFields{} : it->second;
}

void PutPlayerValues(Napi::Env env, Napi::Object& row, WorldState& world,
                     uint32_t race, const std::vector<FormDesc>& templateChain,
                     const WorldState::PlayerBaseFields& overrides)
{
  auto original = ValueRow(env, GetBaseActorValues(&world, 0x7, race, templateChain, false));
  auto value = ValueRow(env, GetBaseActorValues(&world, 0x7, race, templateChain));
  // The two movement AVs are owned by the local Skyrim actor. Carry weight
  // does not come from RACE DATA and no reliable realm-wide record exists;
  // null asks the owner to retain its actual base. SpeedMult starts at 100.
  original.Set("carryWeight", env.Null());
  original.Set("speedMult", Napi::Number::New(env, 100));
  const auto resolved = world.PlayerBaseFieldsFor(race);
  auto carry = resolved.find(AV::CarryWeight);
  auto speed = resolved.find(AV::SpeedMult);
  value.Set("carryWeight", carry == resolved.end() ? env.Null() : Napi::Value(Napi::Number::New(env, carry->second)));
  value.Set("speedMult", Napi::Number::New(env, speed == resolved.end() ? 100.f : speed->second));
  row.Set("original", original);
  row.Set("value", value);
  row.Set("overrides", OverrideRow(env, overrides));
}
}

Napi::Value ScampServer::SupportsPlayerBaseMovement(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), true);
}

Napi::Value ScampServer::GetPlayerBaseCatalog(const Napi::CallbackInfo& info)
{
  try {
    auto env = info.Env();
    auto result = Napi::Object::New(env);
    auto races = Napi::Array::New(env);
    auto& world = partOne->worldState;
    auto& browser = partOne->GetEspm().GetBrowser();
    uint32_t index = 0;
    for (const auto& lookup : browser.GetDistinctRecordsByType(espm::RACE::kType)) {
      const auto id = lookup.ToGlobalId(lookup.rec->GetId());
      if (!world.IsPlayableRace(id)) continue;
      auto row = Napi::Object::New(env);
      SetCommonRow(env, row, id, lookup.rec, world);
      PutPlayerValues(env, row, world, id, {}, OptionsFor(world, id));
      races.Set(index++, row);
    }
    result.Set("global", OverrideRow(env, OptionsFor(world, 0)));
    result.Set("races", races);
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetPlayerBaseOverrides(const Napi::CallbackInfo& info)
{
  try {
    auto& world = partOne->worldState;
    const auto rows = NapiHelper::ExtractArray(info[0], "overrides");
    if (rows.Length() > kMaxOverrides) throw std::runtime_error("Too many player base rows");
    WorldState::PlayerBaseOverrides values;
    for (uint32_t i = 0; i < rows.Length(); ++i) {
      const auto row = NapiHelper::ExtractObject(rows.Get(i), "override");
      const auto desc = NapiHelper::ExtractString(row.Get("desc"), "race descriptor");
      uint32_t id = 0;
      if (desc != "*") {
        id = FormDesc::FromString(desc).ToFormId(world.espmFiles);
        if (!id || FormDesc::FromFormId(id, world.espmFiles).ToString() != desc) {
          throw std::runtime_error("Noncanonical player race descriptor");
        }
      }
      const auto value = NapiHelper::ExtractObject(row.Get("value"), "base values");
      const auto keys = value.GetPropertyNames();
      WorldState::PlayerBaseFields fields;
      for (uint32_t j = 0; j < keys.Length(); ++j) {
        const auto key = NapiHelper::ExtractString(keys.Get(j), "field");
        const auto it = std::find_if(std::begin(kPlayerBaseFields), std::end(kPlayerBaseFields),
          [&](const auto& field) { return key == field.first; });
        if (it == std::end(kPlayerBaseFields)) throw std::runtime_error("Unknown player base field");
        fields.emplace(it->second, NapiHelper::ExtractFloat(value.Get(key), "base value"));
      }
      if (!values.emplace(id, std::move(fields)).second) throw std::runtime_error("Duplicate player base race");
    }
    world.ReplacePlayerBaseOverrides(std::move(values));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetPlayerBaseValues(const Napi::CallbackInfo& info)
{
  try {
    auto env = info.Env();
    auto& world = partOne->worldState;
    const auto id = NapiHelper::ExtractUInt32(info[0], "actor id");
    auto& actor = world.GetFormAt<MpActor>(id);
    if (actor.GetBaseId() != 0x7) return env.Null();
    const auto race = actor.GetRaceId();
    auto row = Napi::Object::New(env);
    PutPlayerValues(env, row, world, race, actor.GetTemplateChain(), world.PlayerBaseFieldsFor(race));
    return row;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetCombatRuleOverrides(const Napi::CallbackInfo& info)
{
  auto env = info.Env();
  auto row = Napi::Object::New(env);
  const auto& rules = partOne->worldState.GetCombatRuleOverrides();
  row.Set("playerToPlayer", Napi::Number::New(env, rules.playerToPlayer));
  row.Set("playerToNpc", Napi::Number::New(env, rules.playerToNpc));
  row.Set("npcToPlayer", Napi::Number::New(env, rules.npcToPlayer));
  row.Set("sneakAttack", Napi::Number::New(env, rules.sneakAttack));
  return row;
}

Napi::Value ScampServer::SetCombatRuleOverrides(const Napi::CallbackInfo& info)
{
  try {
    const auto row = NapiHelper::ExtractObject(info[0], "combat rules");
    if (row.GetPropertyNames().Length() != 4) {
      throw std::runtime_error("Expected the four combat rule percentages");
    }
    WorldState::CombatRuleOverrides rules;
    rules.playerToPlayer = NapiHelper::ExtractFloat(row.Get("playerToPlayer"), "playerToPlayer");
    rules.playerToNpc = NapiHelper::ExtractFloat(row.Get("playerToNpc"), "playerToNpc");
    rules.npcToPlayer = NapiHelper::ExtractFloat(row.Get("npcToPlayer"), "npcToPlayer");
    rules.sneakAttack = NapiHelper::ExtractFloat(row.Get("sneakAttack"), "sneakAttack");
    partOne->worldState.SetCombatRuleOverrides(rules);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetSpellDamageCatalog(const Napi::CallbackInfo& info)
{
  try {
    auto env = info.Env();
    auto result = Napi::Array::New(env);
    auto& world = partOne->worldState;
    auto& browser = partOne->GetEspm().GetBrowser();
    uint32_t index = 0;
    for (const auto& lookup : browser.GetDistinctRecordsByType(espm::SPEL::kType)) {
      if (!lookup.rec || (lookup.rec->GetFlags() & kDeletedRecordFlag)) {
        continue;
      }
      const float damage = TES5DamageFormula::GetBaseSpellDamage(world, lookup);
      if (!std::isfinite(damage) || damage <= 0.f) {
        continue;
      }
      const auto id = lookup.ToGlobalId(lookup.rec->GetId());
      auto row = Napi::Object::New(env);
      SetCommonRow(env, row, id, lookup.rec, world);
      row.Set("original", Napi::Number::New(env, damage));
      result.Set(index++, row);
    }
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetSpellDamageOverrides(const Napi::CallbackInfo& info)
{
  try {
    const auto rows = NapiHelper::ExtractArray(info[0], "overrides");
    if (rows.Length() > kMaxOverrides) {
      throw std::runtime_error("Too many spell overrides");
    }
    auto& world = partOne->worldState;
    auto& browser = partOne->GetEspm().GetBrowser();
    std::unordered_map<uint32_t, float> values;
    for (uint32_t i = 0; i < rows.Length(); ++i) {
      const auto row = NapiHelper::ExtractObject(rows.Get(i), "override");
      const auto id = NapiHelper::ExtractUInt32(row.Get("id"), "spell id");
      const auto value = NapiHelper::ExtractFloat(row.Get("value"), "spell damage");
      const auto lookup = browser.LookupById(id);
      if (!std::isfinite(value) || value < 0.f || value > 10000.f ||
          !lookup.rec || lookup.rec->GetType() != "SPEL" ||
          (lookup.rec->GetFlags() & kDeletedRecordFlag)) {
        throw std::runtime_error("Invalid spell damage override");
      }
      const float original = TES5DamageFormula::GetBaseSpellDamage(world, lookup);
      if (!std::isfinite(original) || original <= 0.f ||
          !values.emplace(id, value).second) {
        throw std::runtime_error("Invalid spell damage override");
      }
    }
    world.spellDamageOverrides = std::move(values);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetEquipmentBaseCatalog(const Napi::CallbackInfo& info)
{
  try {
    auto env = info.Env();
    auto result = Napi::Array::New(env);
    auto& world = partOne->worldState;
    auto& browser = partOne->GetEspm().GetBrowser();
    auto& cache = world.GetEspmCache();
    uint32_t index = 0;
    for (const auto* type : { "WEAP", "AMMO" }) {
      for (const auto& lookup : browser.GetDistinctRecordsByType(type)) {
        if (!lookup.rec || (lookup.rec->GetFlags() & kDeletedRecordFlag)) {
          continue;
        }
        const auto id = lookup.ToGlobalId(lookup.rec->GetId());
        float original = 0.f;
        if (std::strcmp(type, "WEAP") == 0) {
          const auto data =
            reinterpret_cast<const espm::WEAP*>(lookup.rec)->GetData(cache);
          if (!data.weapData) {
            continue;
          }
          original = data.weapData->damage;
        } else {
          const auto data =
            reinterpret_cast<const espm::AMMO*>(lookup.rec)->GetData(cache);
          if ((lookup.rec->GetFlags() & kNonPlayableAmmoFlag) ||
              !data.projectile || !std::isfinite(data.damage)) {
            continue;
          }
          original = data.damage;
        }
        auto row = Napi::Object::New(env);
        SetCommonRow(env, row, id, lookup.rec, world);
        row.Set("kind", type);
        row.Set("original", Napi::Number::New(env, original));
        result.Set(index++, row);
      }
    }
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetEquipmentBaseOverrides(const Napi::CallbackInfo& info)
{
  try {
    const auto rows = NapiHelper::ExtractArray(info[0], "overrides");
    if (rows.Length() > kMaxOverrides) {
      throw std::runtime_error("Too many equipment overrides");
    }
    EquipmentBaseOverrides::Values weapons, ammo;
    auto& browser = partOne->GetEspm().GetBrowser();
    for (uint32_t i = 0; i < rows.Length(); ++i) {
      const auto row = NapiHelper::ExtractObject(rows.Get(i), "override");
      const auto id = NapiHelper::ExtractUInt32(row.Get("id"), "id");
      const auto value = NapiHelper::ExtractFloat(row.Get("value"), "value");
      const auto kind = NapiHelper::ExtractString(row.Get("kind"), "kind");
      if (kind != "WEAP" && kind != "AMMO") {
        throw std::runtime_error("Invalid equipment kind");
      }
      const auto lookup = browser.LookupById(id);
      if (!lookup.rec || (lookup.rec->GetFlags() & kDeletedRecordFlag)) {
        throw std::runtime_error("Equipment record unavailable");
      }
      if (lookup.rec->GetType().ToString() != kind) {
        throw std::runtime_error("Equipment type mismatch");
      }
      auto& values = kind == "WEAP" ? weapons : ammo;
      if (!values.emplace(id, value).second) {
        throw std::runtime_error("Duplicate equipment override");
      }
    }
    // Replace checks every value (whole numbers 0..32767) before it swaps.
    partOne->worldState.equipmentBaseOverrides.Replace(std::move(weapons),
                                                       std::move(ammo));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::ConfigureDungeonReward(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "refrId");
    const auto command = NapiHelper::ExtractString(info[1], "command");
    auto& reference =
      partOne->worldState.GetFormAt<MpObjectReference>(id);
    reference.ConfigureDungeonReward(command);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetNpcCombatStats(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "actorId");
    nlohmann::json stats;
    if (!info[1].IsNull() && !info[1].IsUndefined()) {
      stats = nlohmann::json::parse(
        NapiHelper::ExtractString(info[1], "stats"));
    }
    partOne->worldState.GetFormAt<MpActor>(id).SetNpcCombatStats(stats);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetRisen(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "actorId");
    const auto risen = NapiHelper::ExtractBoolean(info[1], "risen");
    partOne->worldState.GetFormAt<MpActor>(id).SetRisen(risen);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

/*
  What this build supports, as the package's addendum asks a host to say
  (its table, "Enable after verifying"):
    durableFences       the fence methods are real, and true only when the
                        attached save storage acknowledges a save once it is
                        durable and correlates each batch's outcome (MongoDB
                        here). A fence's references go in one save batch;
                        a batch that fails is retried whole, and the fence
                        waits for it.
    dungeonRewards, dungeonRuntimeVersion 2
                        configureDungeonReward, the reward state saved on
                        the chest, and its activation gate.
    cellDesignOriginalMovementVersion 0
                        Original furnishing transforms and recovery are not
                        yet integrated with Thornswood's furniture system.
    cellDesignObjectIdentityVersion 1
                        The persisted UUID index resolves only current,
                        dynamic, non-deleted objects outside retirement.
*/
Napi::Value ScampServer::GetPersistenceCapabilities(
  const Napi::CallbackInfo& info)
{
  auto env = info.Env();
  auto result = Napi::Object::New(env);
  result.Set("version", Napi::Number::New(env, 1));
  result.Set("durableFences",
             Napi::Boolean::New(env,
                                partOne->worldState.SupportsPersistenceFences()));
  result.Set("dungeonRewards", Napi::Boolean::New(env, true));
  result.Set("dungeonRuntimeVersion", Napi::Number::New(env, 2));
  result.Set("cellDesignOriginalMovementVersion", Napi::Number::New(env, 0));
  result.Set("cellDesignObjectIdentityVersion", Napi::Number::New(env, 1));
  result.Set("npcCombatStats", Napi::Boolean::New(env, true));
  return result;
}

Napi::Value ScampServer::BeginPersistenceFence(const Napi::CallbackInfo& info)
{
  try {
    const auto input = NapiHelper::ExtractArray(info[0], "formIds");
    if (input.Length() == 0 || input.Length() > 64) {
      throw std::runtime_error("formIds must contain 1-64 entries");
    }
    std::vector<uint32_t> ids;
    for (uint32_t i = 0; i < input.Length(); ++i) {
      const auto value = input.Get(i);
      if (!value.IsNumber()) {
        throw std::runtime_error("formId must be a uint32");
      }
      const auto number = value.As<Napi::Number>();
      const auto id = number.Uint32Value();
      if (number.DoubleValue() != static_cast<double>(id)) {
        throw std::runtime_error("formId must be a uint32");
      }
      ids.push_back(id);
    }
    return Napi::Number::New(info.Env(),
                             partOne->worldState.BeginPersistenceFence(ids));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::PollPersistenceFence(const Napi::CallbackInfo& info)
{
  try {
    return Napi::Boolean::New(
      info.Env(),
      partOne->worldState.PollPersistenceFence(
        NapiHelper::ExtractUInt32(info[0], "ticket")));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::CancelPersistenceFence(const Napi::CallbackInfo& info)
{
  try {
    partOne->worldState.CancelPersistenceFence(
      NapiHelper::ExtractUInt32(info[0], "ticket"));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}
