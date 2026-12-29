#include "Hooks.h"
#include "ArrowLandedHook.h"
#include "BoundNativeNames.h"
#include "CompassDotsHook.h"
#include "EventHandler.h"
#include "FallDamageHook.h"
#include "FootfallHook.h"
#include "ItemNameStackHook.h"
#include "MagicApi.h"
#include "MenuOpenKeyBlockHook.h"
#include "QuietCastingHook.h"
#include "ValueModifierEffectHook.h"
#include <mutex>

namespace hook::internal {

uintptr_t GetAllocationBase(void* ptr)
{
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(ptr, &mbi, sizeof(mbi))) {
    return reinterpret_cast<uintptr_t>(mbi.AllocationBase);
  }
  return 0;
}

std::mutex g_mutex;
std::vector<std::tuple<std::string, std::string, RE::BSScript::IFunction*,
                       uintptr_t, uintptr_t, uintptr_t>>
  g_boundNatives;
BoundNativeNames g_boundNativeNames;
}

/**
 * @brief This hooks into the game main cycle
 * which behaves much like "our" tick cycle
 * but with a slight artificial delay between ticks.
 * Is mostly used for testing atm.
 */
struct OnFrameUpdate
{
  static void thunk(std::int64_t unk) { func(unk); };
  static inline REL::Relocation<decltype(&thunk)> func;
};

void InstallOnFrameUpdateHook()
{
  Hooks::write_thunk_call<OnFrameUpdate>(
    Offsets::Hooks::FrameUpdate.address());
}

struct OnConsoleVPrint
{
  static void thunk(void* unk1, const char* msg)
  {
    if (msg) {
      EventHandler::SendEventConsoleMsg(msg);
    }

    func(unk1, msg);
  };
  static inline REL::Relocation<decltype(&thunk)> func;
};

void InstallOnConsoleVPrintHook()
{
  Hooks::write_thunk_call<OnConsoleVPrint>(Offsets::Hooks::VPrint.address());
}

void BindNativeMethod(RE::BSScript::Internal::VirtualMachine* thisArg,
                      RE::BSScript::IFunction* func);

decltype(&BindNativeMethod) _BindNativeMethod;

void HookVirtualMachineBind()
{
  spdlog::info("Hooking VirtualMachine::Bind");
  REL::Relocation<std::uintptr_t> Vtbl{
    RE::BSScript::Internal::VirtualMachine::VTABLE[0]
  };
  _BindNativeMethod = reinterpret_cast<decltype(_BindNativeMethod)>(
    Vtbl.write_vfunc(0x18, BindNativeMethod));
}

void BindNativeMethod(RE::BSScript::Internal::VirtualMachine* thisArg,
                      RE::BSScript::IFunction* func)
{
  uint8_t* raw = reinterpret_cast<uint8_t*>(func);
  uintptr_t realFunc = *reinterpret_cast<uintptr_t*>(raw + 0x50);

  uintptr_t moduleBase =
    hook::internal::GetAllocationBase(reinterpret_cast<void*>(realFunc));
  uintptr_t funcOffset = realFunc - moduleBase;

  auto skse = (uintptr_t)GetModuleHandleA("skse64_1_6_1170.dll");

  uintptr_t isLongSignature =
    moduleBase == skse ? *reinterpret_cast<uint8_t*>(raw + 0x58) : 0;

  const char* funcName = func ? func->GetName().data() : "<null func>";
  const char* className =
    func ? func->GetObjectTypeName().data() : "<null IFunction>";
  // Building the byte dump for every binding delays the first input even
  // at the normal info level. Keep it inside the same gate as the output.
  if (spdlog::should_log(spdlog::level::trace)) {
    std::stringstream memory;
    for (int i = 0; i < 100; ++i) {
      if (i % 8 == 0)
        memory << std::hex << '[' << i << ']' << ' ';
      memory << std::hex << static_cast<int>(raw[i]) << ' ';
    }
    spdlog::trace("VirtualMachine::Bind called {} {} {} funcOffset={:x}, "
                  "realFunc={:x}, moduleBase={:x}",
                  className, funcName, memory.str(), funcOffset, realFunc,
                  moduleBase);
  }

  if (func) {
    std::lock_guard<std::mutex> lock(hook::internal::g_mutex);
    hook::internal::g_boundNatives.push_back(
      { className, funcName, func, moduleBase, funcOffset, isLongSignature });
    hook::internal::g_boundNativeNames.Add(className, funcName);
  }

  _BindNativeMethod(thisArg, func);
}

std::vector<std::tuple<std::string, std::string, RE::BSScript::IFunction*,
                       uintptr_t, uintptr_t, uintptr_t>>
Hooks::GetBoundNatives()
{
  std::lock_guard<std::mutex> lock(hook::internal::g_mutex);
  return hook::internal::g_boundNatives;
}

std::vector<std::string> Hooks::GetBoundNativeNames(
  const std::string& className)
{
  std::lock_guard<std::mutex> lock(hook::internal::g_mutex);
  return hook::internal::g_boundNativeNames.Get(className);
}

void Hooks::Install()
{
  // InstallOnFrameUpdateHook();
  InstallOnConsoleVPrintHook();
  HookVirtualMachineBind();
  // THORNSWOOD PATCH (Thornswood #1016)
  MenuOpenKeyBlockHook::Install();
  MagicApi::InstallSpellcastingRobeCheck();
  // THORNSWOOD PATCH (Thornswood #7169)
  ItemNameStackHook::Install();
  // THORNSWOOD PATCH (Thornswood #8410)
  ValueModifierEffectHook::Install();
  // THORNSWOOD PATCH (Thornswood #8993)
  ArrowLandedHook::Install();
  // THORNSWOOD PATCH (Thornswood #8899)
  FallDamageHook::Install();
  // THORNSWOOD PATCH (Thornswood #9533)
  FootfallHook::Install();
  // THORNSWOOD PATCH (Thornswood #9816)
  CompassDotsHook::Install();
  // THORNSWOOD PATCH (Thornswood #9823)
  QuietCastingHook::Install();

  logger::info("CommonLib hooks installed.");
}
