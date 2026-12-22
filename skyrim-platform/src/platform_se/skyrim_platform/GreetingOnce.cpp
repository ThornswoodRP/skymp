#include "GreetingOnce.h"
#include "GreetingLines.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

// Thornswood #9537. Why, and what the bytes are: platform_lib/GreetingLines.h.
namespace {
namespace G = GreetingLines;
SKSE::Trampoline g_trampoline("Greeting once");
std::atomic_bool g_installed{ false };

G::Said& SaidLines()
{
  static auto* said = new G::Said;
  return *said;
}

// One log line for each NPC the first time a repeat is left unsaid, so a
// session's log shows the patch at work without a line every 5 seconds.
void LogOnce(RE::FormID actor, RE::FormID line)
{
  static auto* m = new std::mutex;
  static auto* seen = new std::unordered_set<RE::FormID>;
  std::lock_guard l(*m);
  if (seen->insert(actor).second) {
    logger::info("greeting: ref {:X} had said line {:X} on this approach and "
                 "did not repeat it",
                 actor, line);
  }
}

float Setting(std::uint32_t id)
{
  return *reinterpret_cast<const float*>(REL::ID(id).address());
}

// In place of 39632's call to 37367(actor, no line).
void Greet(RE::Actor* actor, RE::TESTopicInfo*)
{
  static REL::Relocation<RE::TESTopicInfo*(RE::Actor*)> pick{ REL::ID(
    G::kPickId) };
  static REL::Relocation<void(RE::Actor*, RE::TESTopicInfo*)> say{ REL::ID(
    G::kSayId) };
  static REL::Relocation<bool(RE::AIProcess*)> isGreeting{ REL::ID(
    G::kIsGreetingId) };
  static REL::Relocation<void(RE::AIProcess*, float)> setTimer{ REL::ID(
    G::kSetTimerId) };

  auto* process = actor->GetActorRuntimeData().currentProcess;
  if (!process) {
    return;
  }
  RE::TESTopicInfo* line = nullptr;
  const bool isNew = G::Hello(
    SaidLines(), actor->GetHandle().native_handle(),
    [&] {
      line = pick(actor);
      return line ? line->GetFormID() : 0;
    },
    [&] {
      say(actor, line);
      return isGreeting(process);
    },
    [&] { setTimer(process, Setting(G::kTimerSettingId)); });
  if (!isNew) {
    LogOnce(actor->GetFormID(), line->GetFormID());
  }
}

bool SamePlace(const RE::TESObjectREFR* a, const RE::TESObjectREFR* b)
{
  if (const auto* world = a->GetWorldspace()) {
    return world == b->GetWorldspace();
  }
  return a->GetParentCell() && a->GetParentCell() == b->GetParentCell();
}
}

bool GreetingOnce::Install()
{
  if (g_installed.load()) return true;
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("greeting: unsupported runtime; NPCs repeat their hellos");
    return false;
  }
  const auto check = REL::ID(G::kCheckId).address();
  if (!G::Matches(reinterpret_cast<const std::uint8_t*>(check))) {
    logger::error("greeting: native bytes differ at {:X}; no patch installed",
                  check - REL::Module::get().base());
    return false;
  }
  g_trampoline.create(64);
  g_trampoline.write_call<5>(check + G::kCallOffset, &Greet);
  g_installed.store(true);
  logger::info("greeting: NPCs say each hello once per approach");
  return true;
}

void GreetingOnce::Update()
{
  auto& said = SaidLines();
  const auto actors = said.Actors();
  if (actors.empty()) {
    return;
  }
  const auto* person = RE::PlayerCharacter::GetSingleton();
  const float greetingDistance = Setting(G::kDistanceSettingId);
  for (const auto handle : actors) {
    const auto actor = RE::Actor::LookupByHandle(handle);
    if (!person || !actor ||
        G::ApproachOver(
          SamePlace(person, actor.get()),
          person->GetPosition().GetDistance(actor->GetPosition()),
          greetingDistance)) {
      said.Forget(handle);
    }
  }
}
