#include "DoorFade.h"
#include "DoorFadePatch.h"
#include <atomic>

// Thornswood #8996. Why, and what the bytes are: platform_lib/DoorFadePatch.h.
namespace {
namespace P = DoorFadePatch;
SKSE::Trampoline g_trampoline("Door fade");
std::atomic_bool g_installed{ false };

// Called with an automatic door's reference when the player walks into it.
// Yes means the door waits for the server: the press is made here, as the
// game's fade makes it once the screen is black, and no fade starts.
bool PressedForServer(RE::TESObjectREFR* door)
{
  if (!door || !door->IsActivationBlocked()) {
    return false;
  }
  auto* player = RE::PlayerCharacter::GetSingleton();
  // The game's own callback presses no door for a body.
  if (player &&
      player->AsActorState()->GetLifeState() == RE::ACTOR_LIFE_STATE::kAlive) {
    const std::uint32_t handle = door->GetHandle().native_handle();
    *reinterpret_cast<std::uint32_t*>(
      reinterpret_cast<std::uintptr_t>(player) + P::kPressedDoor) = handle;
  }
  logger::info("door fade: {:X} waits for the server, so the game starts no "
               "fade of its own",
               door->GetFormID());
  return true;
}
}

bool DoorFade::Install()
{
  if (g_installed.load())
    return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("door fade: unsupported runtime; a door the server answers "
                  "still fades on its own");
    return false;
  }
  const auto window = REL::ID(P::kFunctionId).address() + P::kWindowOffset;
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(window))) {
    logger::error("door fade: native bytes differ at {:X}; no patch installed",
                  window - REL::Module::get().base());
    return false;
  }
  if (P::CallTarget(window, P::kHandleCall) !=
        REL::ID(P::kHandleId).address() ||
      P::CallTarget(window, P::kFadeCall) != REL::ID(P::kFadeId).address()) {
    logger::error("door fade: the window does not call what it was read with; "
                  "no patch installed");
    return false;
  }
  const auto write =
    REL::ID(P::kCallbackId).address() + P::kCallbackWriteOffset;
  if (!P::CallbackMatches(reinterpret_cast<const std::uint8_t*>(write))) {
    logger::error("door fade: the game's callback does not press a door the "
                  "way it was read; no patch installed");
    return false;
  }

  g_trampoline.create(64);
  const auto stubBytes =
    P::Stub(reinterpret_cast<std::uintptr_t>(&PressedForServer),
            window + P::kFade, window + P::kNoFade);
  auto* stub = g_trampoline.allocate(stubBytes.size());
  std::memcpy(stub, stubBytes.data(), stubBytes.size());
  const auto replacement =
    P::Replacement(window, reinterpret_cast<std::uintptr_t>(stub));
  REL::safe_write(window + P::kSite, replacement.data(), replacement.size());
  g_installed.store(true);
  logger::info("door fade: a door the server answers starts no fade of its "
               "own");
  return true;
}
