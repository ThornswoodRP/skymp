#include "FootfallHook.h"
#include "Footfalls.h"

/*
  THORNSWOOD PATCH (Thornswood #9533). The game's own listener for footfalls
  is BGSImpactManager's first base, whose virtual 1 is ProcessEvent. A silent
  footfall is not passed to it, so neither its sound nor its dust is made.
  Every other listener, the scripts' "footstep" event among them, still hears
  of it.
*/
namespace {
using Event = RE::BGSFootstepEvent;
using ProcessEventFn = RE::BSEventNotifyControl(RE::BSTEventSink<Event>*,
                                                const Event*,
                                                RE::BSTEventSource<Event>*);
ProcessEventFn* _ProcessEvent = nullptr;

// The switch Debug.ToggleCollisions flips (Address Library id 400334), 1
// while collisions are off. Only known for 1.6.1170, and null elsewhere.
const bool* g_collisionsOff = nullptr;

bool IsSilent(const Event* event)
{
  if (!event) {
    return false;
  }
  const auto actor = event->actor.get();
  if (!actor) {
    return false;
  }
  const bool flying =
    g_collisionsOff && *g_collisionsOff && actor->IsPlayerRef();
  const auto process = actor->GetActorRuntimeData().currentProcess;
  const auto middleHigh = process ? process->middleHigh : nullptr;
  return Footfalls::AreSilent(middleHigh ? middleHigh->alphaMult : 1.f,
                              flying);
}

RE::BSEventNotifyControl ProcessEvent(RE::BSTEventSink<Event>* self,
                                      const Event* event,
                                      RE::BSTEventSource<Event>* source)
{
  if (IsSilent(event)) {
    return RE::BSEventNotifyControl::kContinue;
  }
  return _ProcessEvent(self, event, source);
}
}

void FootfallHook::Install()
{
  if (REL::Module::get().version() == REL::Version(1, 6, 1170, 0)) {
    g_collisionsOff = reinterpret_cast<const bool*>(REL::ID(400334).address());
  }
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BGSImpactManager[0] };
  _ProcessEvent =
    reinterpret_cast<ProcessEventFn*>(vtbl.write_vfunc(0x1, ProcessEvent));
  logger::info("BGSImpactManager hooked so a body out of sight makes no "
               "footstep");
}
