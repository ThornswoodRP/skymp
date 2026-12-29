#include "NoBounty.h"
#include "NoBountyPatch.h"

#include <atomic>

// Thornswood #10415. Why, and what the bytes are:
// platform_lib/NoBountyPatch.h.
namespace {
namespace P = NoBountyPatch;
std::atomic_bool g_installed{ false };
}

bool NoBounty::Install()
{
  if (g_installed.load()) {
    return true;
  }
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("no bounty: unsupported runtime; Skyrim can give bounties");
    return false;
  }
  const auto charge = REL::ID(P::kChargeId).address() + P::kChargeOffset;
  const auto store = REL::ID(P::kStoreId).address();
  if (!P::ChargeMatches(reinterpret_cast<const std::uint8_t*>(charge)) ||
      !P::StoreMatches(reinterpret_cast<const std::uint8_t*>(store))) {
    logger::error("no bounty: native bytes differ at {:X} or {:X}; no patch "
                  "installed and Skyrim can give bounties",
                  charge - REL::Module::get().base(),
                  store - REL::Module::get().base());
    return false;
  }

  REL::safe_write(charge + P::kNotThePlayer, P::kAlways.data(),
                  P::kAlways.size());
  REL::safe_write(store, P::kReturn.data(), P::kReturn.size());
  g_installed.store(true);
  logger::info("no bounty: Skyrim charges no crime and stores no bounty");
  return true;
}
