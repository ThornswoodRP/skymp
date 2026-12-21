#include "PrecipitationOcclusion.h"
#include "PrecipitationOcclusionPatch.h"
#include <atomic>

// Thornswood #8967. Why, and what the bytes are:
// platform_lib/PrecipitationOcclusionPatch.h.
namespace {
namespace P = PrecipitationOcclusionPatch;
SKSE::Trampoline g_trampoline("Precipitation occlusion");
std::atomic_bool g_installed{ false };
std::atomic_bool g_running{ true };

using Pass = void (*)();
Pass g_pass = nullptr;

// Main::Draw's call to the snow and rain pass lands here every frame.
void OcclusionPass()
{
  const bool falls = P::PrecipitationCanFall(RE::Sky::GetSingleton());
  if (falls != g_running.exchange(falls)) {
    logger::info("precipitation occlusion: {}",
                 falls ? "the sky is full again, so the snow and rain pass "
                         "runs"
                       : "no snow or rain can fall under this sky, so the "
                         "snow and rain pass waits");
  }
  if (falls) {
    g_pass();
  }
}
}

bool PrecipitationOcclusion::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("precipitation occlusion: unsupported runtime; the snow "
                  "and rain pass still runs indoors");
    return false;
  }
  const auto thunk = REL::ID(P::kThunkId).address();
  const auto pass = REL::ID(P::kPassId).address();
  if (P::JmpTarget(thunk) != pass) {
    logger::error("precipitation occlusion: {:X} is not the game's jump to "
                  "the snow and rain pass; no patch installed",
                  thunk - REL::Module::get().base());
    return false;
  }
  const auto skyCheck = REL::ID(P::kPrecipitationUpdateId).address() + P::kSkyCheckOffset;
  if (std::memcmp(reinterpret_cast<const void*>(skyCheck),
                  P::kSkyCheck.data(), P::kSkyCheck.size()) != 0) {
    logger::error("precipitation occlusion: the precipitation's own sky "
                  "test is not the one this patch follows; no patch "
                  "installed");
    return false;
  }

  g_pass = reinterpret_cast<Pass>(pass);
  g_trampoline.create(32);
  g_trampoline.write_branch<5>(thunk, &OcclusionPass);
  g_installed.store(true);
  logger::info("precipitation occlusion: the snow and rain pass runs only "
               "when snow or rain can fall");
  return true;
}
