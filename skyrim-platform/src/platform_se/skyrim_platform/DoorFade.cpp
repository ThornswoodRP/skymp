#include "DoorFade.h"
#include "DoorFadePatch.h"
#include <atomic>

// Thornswood #8996. Why, and what the bytes are: platform_lib/DoorFadePatch.h.
namespace {
namespace P = DoorFadePatch;
SKSE::Trampoline g_trampoline("Door fade");
std::atomic_bool g_installed{ false };

// Called from a door's open with the door reference, for the player's press
// of a door that is not automatic. Yes takes the game's no-fade branch.
bool WaitsForServer(RE::TESObjectREFR* door)
{
  if (!door || !door->IsActivationBlocked()) {
    return false;
  }
  logger::info("door fade: {:X} waits for the server, so the game starts no fade of its own",
               door->GetFormID());
  return true;
}
}

bool DoorFade::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("door fade: unsupported runtime; a door the server answers still fades on its own");
    return false;
  }
  const auto window = REL::ID(P::kFunctionId).address() + P::kWindowOffset;
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(window))) {
    logger::error("door fade: native bytes differ at {:X}; no patch installed",
                  window - REL::Module::get().base());
    return false;
  }
  if (P::CallTarget(window, P::kFadeStateCall) != REL::ID(P::kFadeStateId).address() ||
      P::CallTarget(window, P::kNoFadeStepCall) != REL::ID(P::kNoFadeStepId).address()) {
    logger::error("door fade: the window does not call what it was read with; no patch installed");
    return false;
  }

  g_trampoline.create(64);
  const auto stubBytes = P::Stub(reinterpret_cast<std::uintptr_t>(&WaitsForServer),
                                 window + P::kFadeCheck, window + P::kNoFade);
  auto* stub = g_trampoline.allocate(stubBytes.size());
  std::memcpy(stub, stubBytes.data(), stubBytes.size());
  const auto replacement = P::Replacement(window, reinterpret_cast<std::uintptr_t>(stub));
  REL::safe_write(window + P::kSite, replacement.data(), replacement.size());
  g_installed.store(true);
  logger::info("door fade: a door the server answers starts no fade of its own");
  return true;
}
