#include "PersonBases.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

namespace {
// Never freed: the game destroys forms as it quits, after statics may be
// gone, and the destructor below runs then.
struct Registry
{
  std::mutex m;
  // By the form's own address, as RE::TESForm.
  std::unordered_set<const RE::TESForm*> bases;
};
Registry& Bases()
{
  static auto* bases = new Registry;
  return *bases;
}
std::atomic_bool g_installed{ false };

// TESNPC's slot 0 is its scalar deleting destructor.
using Destroy = void* (*)(RE::TESNPC* npc, std::uint32_t flags);
Destroy g_destroy = nullptr;
void* DestroyNpc(RE::TESNPC* npc, std::uint32_t flags)
{
  {
    auto& b = Bases();
    std::lock_guard l(b.m);
    b.bases.erase(static_cast<const RE::TESForm*>(npc));
  }
  return g_destroy(npc, flags);
}
}

bool PersonBases::Install()
{
  if (g_installed.load()) return true;
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_TESNPC[0] };
  g_destroy = reinterpret_cast<Destroy>(vtbl.write_vfunc(0x0, DestroyNpc));
  g_installed.store(true);
  return true;
}

void PersonBases::Add(RE::TESNPC* npc)
{
  if (!npc) {
    return;
  }
  if (!g_installed.load()) {
    // Without the destructor watch a freed base's address could later name
    // an NPC; keep none rather than risk that.
    logger::error("person bases: not installed; a person's base was not kept");
    return;
  }
  auto& b = Bases();
  std::lock_guard l(b.m);
  b.bases.insert(static_cast<const RE::TESForm*>(npc));
}

bool PersonBases::Contains(const RE::TESForm* base)
{
  if (!base) {
    return false;
  }
  auto& b = Bases();
  std::lock_guard l(b.m);
  return b.bases.count(base) != 0;
}

bool PersonBases::IsPersonsCharacter(RE::Actor* actor)
{
  return actor && Contains(actor->GetBaseObject());
}
