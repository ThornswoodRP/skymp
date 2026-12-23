#include "PickpocketPrompt.h"
#include "PickpocketPromptPatch.h"

#include <atomic>

// Thornswood #8331. Why, and what the bytes are:
// platform_lib/PickpocketPromptPatch.h.
namespace {
namespace P = PickpocketPromptPatch;
SKSE::Trampoline g_trampoline("Pickpocket prompt");
std::atomic_bool g_installed{ false };

// Called from GetActivateText once the game's own three pickpocket checks
// have passed, with the actor the player looks at. Whether the game's own
// Pickpocket line is offered.
//
// Thornswood #8599 (Patrick): robbery is Rob, on Thornswood's panel when you
// look at a person, and Skyrim's own Pickpocket line goes. So no actor
// offers it: every one goes to +0x307, where a race that cannot be
// pickpocketed goes, which writes no line while the player sneaks. The
// line is one answer away from coming back for people only:
// PersonBases::IsPersonsCharacter(actor).
bool OffersPickpocketLine(RE::Actor* actor)
{
  (void)actor;
  return false;
}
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
