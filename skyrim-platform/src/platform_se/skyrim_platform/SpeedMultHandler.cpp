#include "SpeedMultHandler.h"
#include "SpeedMultHandlerPatch.h"

// Thornswood #4663. Why, and what the bytes are:
// platform_lib/SpeedMultHandlerPatch.h.
namespace {
namespace P = SpeedMultHandlerPatch;
}

bool SpeedMultHandler::Install()
{
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("speed mult handler: unsupported runtime; a SpeedMult change waits for a change of pace");
    return false;
  }
  const auto window = REL::ID(P::kDispatcherId).address() + P::kDispatcherWindowOffset;
  if (!P::DispatcherMatches(reinterpret_cast<const std::uint8_t*>(window))) {
    logger::error("speed mult handler: dispatcher bytes differ at {:X}; nothing written",
                  window - REL::Module::get().base());
    return false;
  }
  const auto handler = REL::ID(P::kHandlerId).address();
  if (!P::HandlerMatches(reinterpret_cast<const std::uint8_t*>(handler))) {
    logger::error("speed mult handler: handler bytes differ at {:X}; nothing written",
                  handler - REL::Module::get().base());
    return false;
  }
  const auto carryWeight = REL::ID(P::kCarryWeightHandlerId).address();
  if (P::HandlerRefresh(handler) != REL::ID(P::kRefreshId).address() ||
      P::HandlerClear(handler) != P::CarryWeightHandlerClear(carryWeight)) {
    logger::error("speed mult handler: the handler does not call what it was read with; nothing written");
    return false;
  }

  auto* table = reinterpret_cast<std::uintptr_t*>(P::Table(window));
  switch (P::Install(table, REL::ID(P::kInventoryWeightHandlerId).address(),
                     carryWeight, handler)) {
    case P::Result::Written:
      logger::info("speed mult handler: a SpeedMult change now hands the actor its new speeds");
      return true;
    case P::Result::WeightHandlersDiffer:
      logger::error("speed mult handler: the weight handlers are not the ones read; nothing written");
      return false;
    case P::Result::SpeedMultTaken:
      logger::error("speed mult handler: SpeedMult already has a handler; nothing written");
      return false;
  }
  return false;
}
