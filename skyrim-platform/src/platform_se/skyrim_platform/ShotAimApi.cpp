#include "ShotAimApi.h"
#include "ShotAim.h"

#include <atomic>

// Thornswood #10192. Why, and what the bytes are: platform_lib/ShotAim.h.
namespace {
SKSE::Trampoline g_shotAimTrampoline("Shot aim");
std::atomic_bool g_shotAimInstalled{ false };

ShotAim::Aims& ServerShotAims()
{
  static auto* aims = new ShotAim::Aims;
  return *aims;
}

// The handle the shot being fired on this thread is aimed at, 0 for a shot
// the server did not aim. Fire makes the two calls below one after the other
// on one thread, the first always before the second.
thread_local std::uint32_t t_shotAimedAt = 0;

// In place of Fire's first call to 38563(shooter).
bool ShotShooterInCombat(RE::Actor* shooter)
{
  static REL::Relocation<bool(RE::Actor*)> original{ REL::ID(
    ShotAim::kInCombatId) };
  t_shotAimedAt = 0;
  if (const auto targetId = ServerShotAims().Take(shooter->GetFormID())) {
    if (auto* target = RE::TESForm::LookupByID<RE::Actor>(targetId)) {
      t_shotAimedAt = target->GetHandle().native_handle();
    }
  }
  return t_shotAimedAt ? false : original(shooter);
}

// In place of Fire's call to 39136(process, out): the target's handle,
// written to out, which is what it returns.
std::uint32_t* ShotTargetHandle(RE::AIProcess* process, std::uint32_t* out)
{
  static REL::Relocation<std::uint32_t*(RE::AIProcess*, std::uint32_t*)>
    original{ REL::ID(ShotAim::kGetTargetId) };
  if (!t_shotAimedAt) {
    return original(process, out);
  }
  *out = t_shotAimedAt;
  t_shotAimedAt = 0;
  return out;
}
}

bool ShotAimApi::Install()
{
  if (g_shotAimInstalled.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("shot aim: unsupported runtime; the server's archers can't "
                  "aim");
    return false;
  }
  const auto fire = REL::ID(ShotAim::kFireId).address();
  if (!ShotAim::Matches(reinterpret_cast<const std::uint8_t*>(fire))) {
    logger::error("shot aim: native bytes differ at {:X}; no patch installed",
                  fire - REL::Module::get().base());
    return false;
  }
  g_shotAimTrampoline.create(64);
  g_shotAimTrampoline.write_call<5>(fire + ShotAim::kInCombatCall,
                                    &ShotShooterInCombat);
  g_shotAimTrampoline.write_call<5>(fire + ShotAim::kGetTargetCall,
                                    &ShotTargetHandle);
  g_shotAimInstalled.store(true);
  logger::info("shot aim: a shot the server aims flies at its target");
  return true;
}

Napi::Value ShotAimApi::SetShotTarget(const Napi::CallbackInfo& info)
{
  const auto shooter = NapiHelper::ExtractUInt32(info[0], "shooterFormId");
  const auto target = NapiHelper::ExtractUInt32(info[1], "targetFormId");
  ServerShotAims().Set(shooter, target);
  return info.Env().Undefined();
}

void ShotAimApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set(
    "setShotTarget",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetShotTarget)));
}
