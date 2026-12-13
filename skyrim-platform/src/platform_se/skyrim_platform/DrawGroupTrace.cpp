#include "DrawGroupTrace.h"
#include "DrawGroupCount.h"
#include <mutex>
#include <set>
#include <string>
#include <utility>

// Thornswood #8967. Why, and what the game does:
// platform_lib/DrawGroupCount.h. The ids and offsets below were read from
// the 1.6.1170 executable (the evidence is Thornswood-Ops issues/8967.md);
// Install checks the one it writes over and changes nothing on any other
// runtime.
namespace {
namespace C = DrawGroupCount;

// BSShaderAccumulator's group start, at its vtable +0x140: a thunk that
// passes its batch renderer to 107670, which takes a slot of the table.
constexpr std::uint64_t kStartGroup = 106602;
constexpr std::size_t kStartGroupSlot = 0x140 / sizeof(void*);
// The table's count, before a group takes its slot.
constexpr std::uint64_t kGroupCount = 415271;
// The culling starts one group per BSOrderedNode (76558 asks 108126 for the
// geometry's nearest node whose NiRTTI is BSOrderedNode's, id 415306, so that
// class exactly) and hands the group start that node's world bound centre.
// The node is told by its vtable, so nothing of an object this trace does
// not know is called.
constexpr std::uintptr_t kWorldBoundCentre = 0xE4; // NiAVObject::worldBound
// What the snow and rain pass (26175, 26183) reads off the sky.
constexpr std::ptrdiff_t kSkyCurrentWeather = 0x48;
constexpr std::ptrdiff_t kSkyOverrideWeather = 0x60;
constexpr std::ptrdiff_t kSkyPrecipitation = 0xA0;
constexpr std::ptrdiff_t kSkyMode = 0x1BC;
constexpr std::ptrdiff_t kPrecipitationAccumulator = 0x58;

// An owner is the reference the ordered node belongs to, or the node itself
// when none of its parents carries one.
constexpr std::uint64_t kRefKey = 1ull << 63;

using StartGroup = void* (*)(void*, const RE::NiPoint3*);
StartGroup g_startGroup = nullptr;

std::mutex g_mutex;
C::Slots g_slots;
std::uint32_t g_notOrdered = 0;
std::set<std::pair<RE::FormID, int>> g_said;

template <class T>
T Member(const void* base, std::ptrdiff_t offset)
{
  return *reinterpret_cast<const T*>(
    reinterpret_cast<const std::uint8_t*>(base) + offset);
}

std::uint64_t OwnerOf(const RE::NiAVObject* node)
{
  for (const RE::NiAVObject* o = node; o; o = o->parent) {
    if (auto* ref = o->GetUserData()) {
      return kRefKey | ref->GetFormID();
    }
  }
  return reinterpret_cast<std::uintptr_t>(node);
}

std::string Describe(std::uint64_t key)
{
  if (key == C::Slots::kUnseen) {
    return "groups another accumulator class started";
  }
  if (key & kRefKey) {
    const auto id = static_cast<RE::FormID>(key);
    auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
    if (!ref) {
      return fmt::format("ref {:08X}, no longer loaded", id);
    }
    auto* base = ref->GetBaseObject();
    const char* model = nullptr;
    if (auto* m = base ? base->As<RE::TESModel>() : nullptr) {
      model = m->GetModel();
    }
    const char* editorId = base ? base->GetFormEditorID() : nullptr;
    const char* name = base ? base->GetName() : nullptr;
    return fmt::format("ref {:08X}, base {:08X} {} \"{}\", model \"{}\"", id,
                       base ? base->GetFormID() : 0, editorId ? editorId : "",
                       name ? name : "", model ? model : "");
  }
  const auto* node = reinterpret_cast<const RE::NiAVObject*>(key);
  return fmt::format("node \"{}\" under no reference", node->name.c_str());
}

void Say(void* accumulator, std::uint32_t index, C::Report due)
{
  const auto* sky = RE::Sky::GetSingleton();
  const void* precipitation =
    sky ? Member<const void*>(sky, kSkyPrecipitation) : nullptr;
  const void* snowPass = precipitation
    ? Member<const void*>(precipitation, kPrecipitationAccumulator)
    : nullptr;
  const auto* weather =
    sky ? Member<const RE::TESWeather*>(sky, kSkyCurrentWeather) : nullptr;
  const auto* forced =
    sky ? Member<const RE::TESWeather*>(sky, kSkyOverrideWeather) : nullptr;
  const auto mode = sky ? Member<std::uint32_t>(sky, kSkyMode) : 0u;

  const auto* player = RE::PlayerCharacter::GetSingleton();
  const auto* cell = player ? player->GetParentCell() : nullptr;
  const char* cellId = cell ? cell->GetFormEditorID() : nullptr;

  logger::info(
    "[draw groups] the {} pass reached {} ({} of {} groups, {} owners, {} not "
    "from an ordered node) in {} {:08X} ({}); sky mode {}, weather {:08X}, "
    "forced weather {:08X}",
    accumulator == snowPass ? "snow and rain from above" : "other",
    C::Name(due), index + 1, C::kTableSize, g_slots.Owners(index),
    g_notOrdered, cellId ? cellId : "", cell ? cell->GetFormID() : 0,
    cell && cell->IsInteriorCell() ? "interior" : "exterior", mode,
    weather ? weather->GetFormID() : 0, forced ? forced->GetFormID() : 0);
  for (const auto& [owner, groups] : g_slots.Top(index, 12)) {
    logger::info("[draw groups]   {} x {}", groups, Describe(owner));
  }
}

void Note(void* accumulator, const RE::NiPoint3* centre)
{
  static const auto count = REL::ID(kGroupCount).address();
  const auto index = *reinterpret_cast<const volatile std::uint32_t*>(count);
  const auto* node = reinterpret_cast<const RE::NiAVObject*>(
    reinterpret_cast<std::uintptr_t>(centre) - kWorldBoundCentre);

  std::lock_guard lock(g_mutex);
  if (index == 0) {
    g_notOrdered = 0;
  }
  static const REL::Relocation<std::uintptr_t> orderedNode{
    RE::VTABLE_BSOrderedNode[0]
  };
  const bool ordered =
    *reinterpret_cast<const std::uintptr_t*>(node) == orderedNode.address();
  if (!ordered) {
    ++g_notOrdered;
  }
  g_slots.Take(index, ordered ? OwnerOf(node) : C::Slots::kUnseen);

  const auto due = C::Due(index);
  if (due == C::Report::None) {
    return;
  }
  if (due == C::Report::Half || due == C::Report::Near) {
    const auto* player = RE::PlayerCharacter::GetSingleton();
    const auto* cell = player ? player->GetParentCell() : nullptr;
    const auto key =
      std::make_pair(cell ? cell->GetFormID() : 0, static_cast<int>(due));
    if (!g_said.insert(key).second) {
      return;
    }
  }
  Say(accumulator, index, due);
}

void* OnStartGroup(void* accumulator, const RE::NiPoint3* centre)
{
  Note(accumulator, centre);
  return g_startGroup(accumulator, centre);
}
}

bool DrawGroupTrace::Install()
{
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("draw group trace: unsupported runtime; not traced");
    return false;
  }
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSShaderAccumulator[0] };
  const auto slot = vtbl.address() + kStartGroupSlot * sizeof(void*);
  if (*reinterpret_cast<const std::uintptr_t*>(slot) !=
      REL::ID(kStartGroup).address()) {
    logger::error("draw group trace: the shader accumulator's group start is "
                  "not the game's own; not traced");
    return false;
  }
  g_startGroup = reinterpret_cast<StartGroup>(
    vtbl.write_vfunc(kStartGroupSlot, OnStartGroup));
  logger::info("draw group trace: a pass that reaches half of the game's {} "
               "draw groups is written down with what started them",
               C::kTableSize);
  return true;
}
