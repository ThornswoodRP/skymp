#include "PickpocketPrompt.h"
#include "PickpocketPromptPatch.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

// Thornswood #8331. Why, and what the bytes are:
// platform_lib/PickpocketPromptPatch.h.
namespace {
namespace P = PickpocketPromptPatch;
SKSE::Trampoline g_trampoline("Pickpocket prompt");
std::atomic_bool g_installed{ false };

// The bases CreateNpc made for people. Never freed: the game destroys forms
// as it quits, after statics may be gone, and the destructor below runs then.
struct PersonBases
{
  std::mutex m;
  std::unordered_set<const RE::TESNPC*> bases;
};
PersonBases& Bases()
{
  static auto* bases = new PersonBases;
  return *bases;
}

// The person's base goes with the form, so a later form at the same address
// is never taken for it. TESNPC's slot 0 is its scalar deleting destructor.
using Destroy = void* (*)(RE::TESNPC* npc, std::uint32_t flags);
Destroy g_destroy = nullptr;
void* DestroyNpc(RE::TESNPC* npc, std::uint32_t flags)
{
  {
    auto& b = Bases();
    std::lock_guard l(b.m);
    b.bases.erase(npc);
  }
  return g_destroy(npc, flags);
}

// Called from GetActivateText once the game's own three pickpocket checks
// have passed, with the actor the player looks at. Whether the game's own
// Pickpocket line is offered.
//
// Thornswood #8599 (Patrick): robbery is Rob, on Thornswood's panel when you
// look at a person, and Skyrim's own Pickpocket line goes. So no actor
// offers it: every one goes to +0x307, where a race that cannot be
// pickpocketed goes, which writes no line while the player sneaks. The
// person bases are still kept, so the line is one answer away from coming
// back for people only.
bool OffersPickpocketLine(RE::Actor* actor)
{
  (void)actor;
  return false;
}
}

void PickpocketPrompt::AddPersonBase(RE::TESNPC* npc)
{
  if (!npc) {
    return;
  }
  auto& b = Bases();
  std::lock_guard l(b.m);
  b.bases.insert(npc);
}

bool PickpocketPrompt::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("pickpocket prompt: unsupported runtime; every actor keeps the game's Pickpocket line");
    return false;
  }
  const auto window = REL::ID(P::kFunctionId).address() + P::kWindowOffset;
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(window))) {
    logger::error("pickpocket prompt: native bytes differ at {:X}; no patch installed",
                  window - REL::Module::get().base());
    return false;
  }
  if (P::SneakCall(window) != REL::ID(24917).address()) {
    logger::error("pickpocket prompt: the window does not ask the sneak check it was read with; no patch installed");
    return false;
  }

  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_TESNPC[0] };
  g_destroy = reinterpret_cast<Destroy>(vtbl.write_vfunc(0x0, DestroyNpc));

  g_trampoline.create(64);
  const auto stubBytes =
    P::Stub(reinterpret_cast<std::uintptr_t>(&OffersPickpocketLine), P::PickpocketText(window),
            window + P::kNoLine, window + P::kWrite);
  auto* stub = g_trampoline.allocate(stubBytes.size());
  std::memcpy(stub, stubBytes.data(), stubBytes.size());
  const auto replacement = P::Replacement(window, reinterpret_cast<std::uintptr_t>(stub));
  REL::safe_write(window + P::kSite, replacement.data(), replacement.size());
  g_installed.store(true);
  logger::info("pickpocket prompt: no actor offers the game's Pickpocket line; robbery is Rob on Thornswood's panel");
  return true;
}
