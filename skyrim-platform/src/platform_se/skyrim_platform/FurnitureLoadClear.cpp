#include "FurnitureLoadClear.h"
#include "FurnitureLoadClearPatch.h"
#include <atomic>

// Thornswood #8722. Why, and what the bytes are: platform_lib/FurnitureLoadClearPatch.h.
namespace {
namespace P = FurnitureLoadClearPatch;
SKSE::Trampoline g_trampoline("Furniture load clear");
std::atomic_bool g_installed{ false };
}

bool FurnitureLoadClear::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("furniture load clear: unsupported runtime; the game's uncancelled furniture load is left as it is");
    return false;
  }
  const auto window = REL::ID(P::kFunctionId).address() + P::kWindowOffset;
  if (!P::Matches(reinterpret_cast<const std::uint8_t*>(window))) {
    logger::error("furniture load clear: native bytes differ at {:X}; no patch installed",
                  window - REL::Module::get().base());
    return false;
  }
  if (P::CancelListCall(window) != REL::ID(P::kCancelListId).address()) {
    logger::error("furniture load clear: the slots are not cancelled through the list cancel they were read with; no patch installed");
    return false;
  }

  g_trampoline.create(64);
  const auto stubBytes = P::Stub(window + P::kSkip, window + P::kCollect);
  auto* stub = g_trampoline.allocate(stubBytes.size());
  std::memcpy(stub, stubBytes.data(), stubBytes.size());
  const auto replacement = P::Replacement(window, reinterpret_cast<std::uintptr_t>(stub));
  REL::safe_write(window + P::kSite, replacement.data(), replacement.size());
  g_installed.store(true);
  logger::info("furniture load clear: clearing an actor's animation sets cancels its queued furniture load");
  return true;
}
