#include "PersonCombat.h"
#include "PersonBases.h"
#include "PersonCombatPatch.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

// Thornswood #8574. Why, and what the bytes are:
// platform_lib/PersonCombatPatch.h.
namespace {
namespace P = PersonCombatPatch;
SKSE::Trampoline g_trampoline("Person combat");
std::atomic_bool g_installed{ false };

// One log line for each copy the first time it is kept out of combat, so a
// session's log shows the patch at work without a line per blow.
struct Seen
{
  std::mutex m;
  std::unordered_set<RE::FormID> refs;
};
Seen& Refused()
{
  static auto* seen = new Seen;
  return *seen;
}

// Called at 38561's entry, on whichever thread starts the combat, with the
// actor that would start it. Yes refuses it: 38561 returns false, as it
// does for the player or the dead.
bool IsPersonsCopy(RE::Actor* actor)
{
  if (!PersonBases::IsPersonsCharacter(actor)) {
    return false;
  }
  auto& seen = Refused();
  std::lock_guard l(seen.m);
  if (seen.refs.insert(actor->GetFormID()).second) {
    logger::info("person combat: kept a person's character (ref {:X}) out of Skyrim's combat",
                 actor->GetFormID());
  }
  return true;
}
}

bool PersonCombat::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("person combat: unsupported runtime; people's characters can start Skyrim's combat");
    return false;
  }
  const auto function = REL::ID(P::kFunctionId).address();
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(function))) {
    logger::error("person combat: native bytes differ at {:X}; no patch installed",
                  function - REL::Module::get().base());
    return false;
  }

  g_trampoline.create(64);
  const auto stubBytes =
    P::Stub(reinterpret_cast<std::uintptr_t>(&IsPersonsCopy), function);
  auto* stub = g_trampoline.allocate(stubBytes.size());
  std::memcpy(stub, stubBytes.data(), stubBytes.size());
  const auto replacement = P::Replacement(function, reinterpret_cast<std::uintptr_t>(stub));
  REL::safe_write(function, replacement.data(), replacement.size());
  g_installed.store(true);
  logger::info("person combat: people's characters never start Skyrim's combat");
  return true;
}
