#include "ServerNpcSpells.h"

#include "ActorCombatValues.h"
#include "EvaluateTemplate.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellLanding.h"
#include "SpellWards.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/IterateFields.h"
#include "libespm/LeveledListBase.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <string_view>

namespace ServerNpcSpells {
namespace {
using EffectType = espm::MGEF::EffectType;
using Flags = espm::MGEF::Flags;
using Delivery = espm::SPEL::Delivery;

// EquipSlot records of Skyrim.esm.
constexpr uint32_t kRightHandSlot = 0x13f42;
constexpr uint32_t kBothHandsSlot = 0x13f45;

/*
  The events the game's own idles (IDLE records of Skyrim.esm, Dawnguard.esm
  and Dragonborn.esm, read on 28 Dec 2026) send each race's graph when it
  casts, by the folder of the race's graph under meshes. A stop is what the
  interrupt idles send. nullptr where the race has no such idle.
*/
struct RaceAnimations
{
  std::string_view folder;
  std::optional<Animations> left;
  std::optional<Animations> right;
};

const std::vector<RaceAnimations>& AllAnimations()
{
  static const Animations kLeft{
    "MLh_SpellAimedStart",
    "MLh_SpellSelfStart",
    "MLh_SpellAimedConcentrationStart",
    "MLh_SpellSelfConcentrationStart",
    "MLh_WardStart",
    "MLh_SpellReady_Event",
    "MLh_SpellRelease_Event",
    "MLh_Equipped_Event",
  };
  static const Animations kRight{
    "MRh_SpellAimedStart",
    "MRh_SpellSelfStart",
    "MRh_SpellAimedConcentrationStart",
    "MRh_SpellSelfConcentrationStart",
    "MRh_WardStart",
    "MRh_SpellReady_Event",
    "MRh_SpellRelease_Event",
    "MRh_Equipped_Event",
  };
  static const std::vector<RaceAnimations> kAll{
    { "actors\\character\\", kLeft, kRight },
    { "actors\\draugr\\", kLeft, std::nullopt },
    { "actors\\dragonpriest\\",
      Animations{ "MLh_SpellFireForgetR_Start", "MLh_SpellFireForgetS_Start",
                  "MLh_SpellConcentrationR_Start",
                  "MLh_SpellConcentrationS_Start", "MLh_Ward_Start",
                  "MLh_SpellReady_Event", "MLh_SpellRelease_Event",
                  "MLh_SpellInterrupt" },
      Animations{ "MRh_SpellFireForgetR_Start", "MRh_SpellFireForgetS_Start",
                  "MRh_SpellConcentrationR_Start",
                  "MRh_SpellConcentrationS_Start",
                  "MRh_SpellConcentrationR_Start", "MRh_SpellReady_Event",
                  "MRh_SpellRelease_Event", "MRh_SpellInterrupt" } },
    { "actors\\falmer\\",
      Animations{ "MLh_SpellAimStart", "MLh_SpellSelfStart",
                  "MLh_SpellConcentrationAimStart",
                  "MLh_SpellConcentrationSelfStart",
                  "MLh_SpellConcentrationSelfStart", "SpellReady",
                  "SpellRelease", "MLh_Equipped_Event" },
      Animations{ "MRh_SpellFireForgetAimStart", nullptr,
                  "MRh_SpellConcentrationAimStart", nullptr, nullptr,
                  "spellReady", "spellRelease", "MRh_Equipped_Event" } },
    { "actors\\hagraven\\",
      Animations{ "Spell_FireForget_LH", "Spell_FireForget_Self",
                  "Spell_Concentration_LH", "Spell_Concentration_Self",
                  "Spell_Concentration_Self", "spellReady", "spellRelease",
                  "spellInterupt" },
      std::nullopt },
    { "actors\\atronachflame\\",
      Animations{ "Spell_FireForget_LH", nullptr, "Spell_Concentration_LH",
                  nullptr, nullptr, "Spell_Ready", "Spell_Release",
                  "Spell_Interrupt" },
      std::nullopt },
    { "actors\\atronachstorm\\",
      Animations{ "Spell_FireForget_Start", nullptr,
                  "Spell_Concentration_Start", nullptr, nullptr,
                  "Spell_Ready", "Spell_Release", "Spell_Interrupt" },
      std::nullopt },
    { "actors\\spriggan\\",
      Animations{ "Spell_FireForget_LH", "Spell_FireForget_Self",
                  "Spell_Concentration_LH", nullptr, nullptr, "Spell_Ready",
                  "Spell_Release", "Spell_Interrupt" },
      std::nullopt },
    { "actors\\vampirelord\\",
      Animations{ "MLh_SpellAimedStart", nullptr,
                  "MLh_SpellAimedConcentrationStart", nullptr, nullptr,
                  "MLh_SpellReady_event", "MLH_SpellRelease_event",
                  "MLh_Equipped_Event" },
      Animations{ "MRh_SpellAimedStart", nullptr,
                  "MRh_SpellAimedConcentrationStart", nullptr, nullptr,
                  "MRh_SpellReady_Event", "MRh_SpellRelease_Event",
                  "MRh_Equipped_Event" } },
    { "actors\\dlc02\\hmdaedra\\",
      Animations{ "MLh_FireForget", nullptr, "MLh_Concentration", nullptr,
                  nullptr, "MLh_SpellReady_event", "Spell_Release",
                  "Spell_Interrupt" },
      Animations{ "MRh_FireForget", nullptr, "MRh_Concentration", nullptr,
                  nullptr, "MRh_SpellReady_Event", "Spell_Release",
                  "Spell_Interrupt" } },
  };
  return kAll;
}

// What a leveled spell list gives an NPC of this level. The game draws once,
// as the NPC is made; here the draw is the NPC's own form id, so it is the
// same every time it is asked.
void ReadList(WorldState& world, const espm::LookupResult& entry, uint32_t npc,
              uint32_t level, int depth, std::set<uint32_t>& spells)
{
  if (!entry.rec || depth > 8) {
    return;
  }
  if (entry.rec->GetType() == espm::SPEL::kType) {
    spells.insert(entry.ToGlobalId(entry.rec->GetId()));
    return;
  }
  if (!(entry.rec->GetType() == "LVSP")) {
    return;
  }
  using List = espm::LeveledListBase;
  const auto data = reinterpret_cast<const List*>(entry.rec)->GetData(
    world.GetEspmCache());
  std::vector<List::Entry> allowed;
  for (size_t i = 0; data.entries && i < data.numEntries; ++i) {
    if (data.entries[i].level <= level) {
      allowed.push_back(data.entries[i]);
    }
  }
  if (allowed.empty()) {
    return;
  }
  if (!(data.leveledItemFlags & List::AllLevels)) {
    uint32_t highest = 0;
    for (const auto& one : allowed) {
      highest = std::max(highest, one.level);
    }
    std::erase_if(allowed,
                  [&](const auto& one) { return one.level != highest; });
  }
  if (!(data.leveledItemFlags & List::UseAll)) {
    allowed = { allowed[npc % allowed.size()] };
  }
  const auto& browser = world.GetEspm().GetBrowser();
  for (const auto& one : allowed) {
    ReadList(world, browser.LookupById(entry.ToGlobalId(one.formId)), npc,
             level, depth + 1, spells);
  }
}

uint32_t SlotOf(WorldState& world, const espm::LookupResult& spell)
{
  uint32_t slot = 0;
  espm::IterateFields_(
    spell.rec,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "ETYP", 4) && size >= sizeof(slot)) {
        std::memcpy(&slot, data, sizeof(slot));
      }
    },
    world.GetEspmCache());
  return slot ? spell.ToGlobalId(slot) : 0;
}

// Its kind, how far it goes and how fast, from its effects.
void ReadEffects(const MpActor& actor, const espm::LookupResult& cast,
                 const SpellLanding::HandCast& read, Spell& spell)
{
  auto& world = *actor.GetParent();
  auto& cache = world.GetEspmCache();
  const auto& browser = world.GetEspm().GetBrowser();
  bool summons = false, wards = false, heals = false, hardens = false;
  bool hasArea = false;
  for (const auto& effect : read.effects) {
    const auto lookup =
      browser.LookupById(cast.ToGlobalId(effect.effectFormId));
    const auto* magic = espm::Convert<espm::MGEF>(lookup.rec);
    if (!magic || !effect.effectItem) {
      continue;
    }
    const auto data = magic->GetData(cache);
    const auto type = data.data.effectType;
    hasArea = hasArea || effect.effectItem->areaOfEffect > 0;
    // Thornswood's own plugin leaves a summoning effect as a script that
    // names its creature, and the gamemode makes it (summons.ts).
    if (type == EffectType::SummonCreature || type == EffectType::Script) {
      const auto creature =
        browser.LookupById(lookup.ToGlobalId(data.associatedFormId));
      summons = summons ||
        (data.associatedFormId && creature.rec &&
         creature.rec->GetType() == espm::NPC_::kType);
    }
    const bool gives = (type == EffectType::ValueMod ||
                        type == EffectType::PeakValueMod) &&
      !data.data.IsFlagSet(Flags::Hostile) &&
      !data.data.IsFlagSet(Flags::Detrimental);
    wards = wards ||
      (type == EffectType::AccumulateMagnitude &&
       data.data.primaryAV == espm::ActorValue::WardPower);
    heals = heals || (gives && data.data.primaryAV == espm::ActorValue::Health);
    hardens = hardens ||
      (gives && data.data.primaryAV == espm::ActorValue::DamageResist);
    if (!data.projectile) {
      continue;
    }
    const auto* projectile = espm::Convert<espm::PROJ>(
      browser.LookupById(lookup.ToGlobalId(data.projectile)).rec);
    if (!projectile) {
      continue;
    }
    const auto flight = projectile->GetData(cache);
    if (std::isfinite(flight.range) && std::isfinite(flight.speed)) {
      spell.range = std::max(spell.range, flight.range);
      spell.speed = std::max(spell.speed, flight.speed);
    }
  }

  const bool harms =
    TES5DamageFormula::GetBaseSpellDamage(world, cast) > 0.f;
  if (summons) {
    spell.kind = Kind::Summon;
  } else if (read.delivery == Delivery::Self) {
    spell.kind = harms ? Kind::Other
      : wards          ? Kind::Ward
      : heals          ? Kind::Heal
      : hardens        ? Kind::Armour
                       : Kind::Other;
  } else if (read.delivery == Delivery::Aimed && harms && spell.range > 0.f) {
    spell.kind = spell.isHeld ? Kind::Stream
      : hasArea               ? Kind::Area
                              : Kind::Bolt;
  }
  if (spell.kind != Kind::Bolt && spell.kind != Kind::Stream &&
      spell.kind != Kind::Area) {
    spell.range = 0.f;
    spell.speed = 0.f;
  } else {
    // The game's own spells are given ranges nobody could aim over, so an
    // NPC keeps to the distance the game's arrows are still aimed at.
    spell.range =
      std::min(spell.range, world.GetGameSetting("fArrowMaxDistance", 2000.f));
  }
}

// Whether the hand can cast: nothing in it, or a one-handed weapon that can
// be put away. A staff casts its own enchantment and stays in the hand.
bool CanCastFrom(const MpActor& actor, size_t hand)
{
  if (hand == 0 && (actor.GetEquippedShield()[0] || actor.GetEquippedShield()[1] ||
                    actor.GetEquippedLight()[0] || actor.GetEquippedLight()[1])) {
    return false;
  }
  auto& world = *actor.GetParent();
  const auto weapons = actor.GetEquippedWeapon();
  for (size_t h = 0; h < weapons.size(); ++h) {
    if (!weapons[h]) {
      continue;
    }
    const auto dnam =
      espm::GetData<espm::WEAP>(weapons[h]->baseId, &world).weapDNAM;
    using Type = espm::WEAP::AnimType;
    if (!dnam || dnam->animType == Type::TwoHandSword ||
        dnam->animType == Type::TwoHandAxe || dnam->animType == Type::Bow ||
        dnam->animType == Type::Crossbow) {
      return false;
    }
    if (h == hand && dnam->animType == Type::Staff) {
      return false;
    }
  }
  return true;
}

std::optional<Spell> StaffIn(const MpActor& actor, size_t hand)
{
  auto& world = *actor.GetParent();
  auto& cache = world.GetEspmCache();
  const auto held = actor.GetEquippedWeapon()[hand];
  if (!held) {
    return std::nullopt;
  }
  const auto lookup = world.GetEspm().GetBrowser().LookupById(held->baseId);
  const auto* weapon = espm::Convert<espm::WEAP>(lookup.rec);
  const auto data =
    weapon ? weapon->GetData(cache) : espm::WEAP::Data();
  if (!data.weapDNAM ||
      data.weapDNAM->animType != espm::WEAP::AnimType::Staff ||
      !data.enchantmentFormId) {
    return std::nullopt;
  }
  Spell spell;
  spell.spellId = lookup.ToGlobalId(data.enchantmentFormId);
  spell.hand = hand;
  spell.isStaff = true;
  return spell;
}
}

const char* NameOf(Kind kind)
{
  switch (kind) {
    case Kind::Bolt:
      return "bolt";
    case Kind::Stream:
      return "stream";
    case Kind::Area:
      return "area";
    case Kind::Heal:
      return "heal";
    case Kind::Ward:
      return "ward";
    case Kind::Armour:
      return "armour";
    case Kind::Summon:
      return "summon";
    case Kind::Other:
      break;
  }
  return "other";
}

const char* Animations::BeginningOf(const Spell& spell) const
{
  if (spell.kind == Kind::Ward) {
    return ward;
  }
  const bool isAimed = spell.range > 0.f;
  return spell.isHeld ? (isAimed ? aimedStream : selfStream)
    : isAimed         ? aimed
                      : self;
}

std::optional<Animations> AnimationsOf(const MpActor& actor, size_t hand)
{
  std::string graph = ActorCombatValues::BehaviorGraph(actor);
  std::transform(graph.begin(), graph.end(), graph.begin(), [](char c) {
    return c == '/' ? '\\'
                    : static_cast<char>(
                        std::tolower(static_cast<unsigned char>(c)));
  });
  for (const auto& race : AllAnimations()) {
    if (graph.starts_with(race.folder)) {
      return hand == 0 ? race.left : race.right;
    }
  }
  return std::nullopt;
}

std::vector<Spell> Of(const MpActor& actor)
{
  std::vector<Spell> spells;
  auto* world = actor.GetParent();
  if (!world || !world->HasEspm()) {
    return spells;
  }
  const auto& browser = world->GetEspm().GetBrowser();
  std::set<uint32_t> known;
  EvaluateTemplateNoThrow<espm::NPC_::UseSpelllist>(
    world, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookup, const auto& npcData) {
      const uint32_t level = PerkEntryPoints::LevelOf(actor).value_or(1);
      for (const uint32_t raw : npcData.spells) {
        ReadList(*world, browser.LookupById(npcLookup.ToGlobalId(raw)),
                 actor.GetFormId(), level, 0, known);
      }
      return true;
    },
    nullptr);

  std::vector<Spell> found;
  for (const uint32_t spellId : known) {
    const auto slot = SlotOf(*world, browser.LookupById(spellId));
    if (slot == kBothHandsSlot) {
      continue;
    }
    Spell spell;
    spell.spellId = spellId;
    spell.hand = slot == kRightHandSlot ? 1 : 0;
    if (CanCastFrom(actor, spell.hand)) {
      found.push_back(spell);
    }
  }
  for (size_t hand = 0; hand < 2; ++hand) {
    if (const auto staff = StaffIn(actor, hand)) {
      found.push_back(*staff);
    }
  }

  for (auto& spell : found) {
    const auto lookup = browser.LookupById(spell.spellId);
    const auto read = SpellLanding::ReadHandCast(lookup, world->GetEspmCache());
    if (!read || read->castType == espm::SPEL::CastType::ConstantEffect) {
      continue;
    }
    spell.isHeld = read->castType == espm::SPEL::CastType::Concentration;
    if (const auto* record = espm::Convert<espm::SPEL>(lookup.rec)) {
      const auto* settings = record->GetData(world->GetEspmCache()).spellItem;
      if (settings && std::isfinite(settings->chargeTime)) {
        spell.charge = std::max(0.f, settings->chargeTime);
      }
    }
    ReadEffects(actor, lookup, *read, spell);
    const auto animations = AnimationsOf(actor, spell.hand);
    if (spell.kind != Kind::Other && animations &&
        animations->BeginningOf(spell)) {
      spells.push_back(spell);
    }
  }
  return spells;
}

}
