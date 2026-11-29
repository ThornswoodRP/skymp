#include "PreloadList.h"
#include <fstream>
#include <optional>
#include <string>
#include <vector>

typedef void (*IpcMessageCallback)(const uint8_t* data, uint32_t length,
                                   void* state);

typedef bool (*SKSEPlugin_Load_Impl)(void*);
typedef uint32_t (*SkyrimPlatform_IpcSubscribe_Impl)(const char*,
                                                     IpcMessageCallback,
                                                     void*);
typedef void (*SkyrimPlatform_IpcUnsubscribe_Impl)(uint32_t);
typedef void (*SkyrimPlatform_IpcSend_Impl)(const char*, const uint8_t*,
                                            uint32_t);

class PlatformImplInterface
{
public:
  static PlatformImplInterface& GetSingleton()
  {
    static PlatformImplInterface instance;
    return instance;
  }

  bool Load(void* skse) { return load(skse); }

  uint32_t IpcSubscribe(const char* systemName, IpcMessageCallback callback,
                        void* state)
  {
    return ipcSubscribe(systemName, callback, state);
  }

  void IpcUnsubscribe(uint32_t subscriptionId)
  {
    return ipcUnsubscribe(subscriptionId);
  }

  void IpcSend(const char* systemName, const uint8_t* data, uint32_t length)
  {
    return ipcSend(systemName, data, length);
  }

private:
  PlatformImplInterface()
  {
    AppendToPathEnv(std::filesystem::current_path() / L"Data" / L"Platform" /
                    L"Distribution" / L"RuntimeDependencies");

    HMODULE skyrimPlatformImpl = LoadLibraryA("SkyrimPlatformImpl.dll");
    if (!skyrimPlatformImpl) {
      throw std::runtime_error(
        "Unable to load SkyrimPlatformImpl.dll: Error " +
        std::to_string(GetLastError()));
    }

    load = reinterpret_cast<SKSEPlugin_Load_Impl>(
      GetProcAddress(skyrimPlatformImpl, "SKSEPlugin_Load_Impl"));
    if (!load) {
      throw std::runtime_error("Unable to find SKSEPlugin_Load_Impl: Error " +
                               std::to_string(GetLastError()));
    }

    ipcSubscribe = reinterpret_cast<SkyrimPlatform_IpcSubscribe_Impl>(
      GetProcAddress(skyrimPlatformImpl, "SkyrimPlatform_IpcSubscribe_Impl"));
    if (!ipcSubscribe) {
      throw std::runtime_error(
        "Unable to find SkyrimPlatform_IpcSubscribe_Impl: Error " +
        std::to_string(GetLastError()));
    }

    ipcSend = reinterpret_cast<SkyrimPlatform_IpcSend_Impl>(
      GetProcAddress(skyrimPlatformImpl, "SkyrimPlatform_IpcSend_Impl"));
    if (!ipcSend) {
      throw std::runtime_error(
        "Unable to find SkyrimPlatform_IpcSend_Impl: Error " +
        std::to_string(GetLastError()));
    }

    ipcUnsubscribe =
      reinterpret_cast<SkyrimPlatform_IpcUnsubscribe_Impl>(GetProcAddress(
        skyrimPlatformImpl, "SkyrimPlatform_IpcUnsubscribe_Impl"));
    if (!ipcUnsubscribe) {
      throw std::runtime_error(
        "Unable to find SkyrimPlatform_IpcUnsubscribe_Impl: Error " +
        std::to_string(GetLastError()));
    }
  }

  SKSEPlugin_Load_Impl load = nullptr;
  SkyrimPlatform_IpcSubscribe_Impl ipcSubscribe = nullptr;
  SkyrimPlatform_IpcSend_Impl ipcSend = nullptr;
  SkyrimPlatform_IpcUnsubscribe_Impl ipcUnsubscribe = nullptr;
};

// Thornswood #7524: the plugins that ask to be loaded before the game's
// global initializers (Data\SKSE\Plugins\<name>_preload.txt beside
// <name>.dll: Engine Fixes and SKSE Menu Framework) are loaded here, in SKSE's
// own preload phase, which SKSE 2.2.7 and later runs from its _initterm_e
// hook, the same moment the d3dx9_42.dll plugin preloader used. So they load
// only when SKSE starts the game. The d3dx9_42 proxy loaded them into every
// start of SkyrimSE.exe, and a start without SKSE crashed 0.2 s after
// loading a cell (measured twice on 29 Nov; the same start with the proxy
// moved aside loaded, saved and quit cleanly).
namespace {

// Initialize() is the export the d3dx9_42 preloader called, and the one
// Engine Fixes installs its early fixes from. No C++ objects here, so the
// call can be guarded: a crash in it is reported in the preload log and on
// screen, and does not take SkyrimPlatform out of the game with it (SKSE
// unloads a plugin whose preload faults).
using PreloadInitialize = void (*)();
bool CallInitialize(PreloadInitialize initialize)
{
  __try {
    initialize();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

std::filesystem::path GameDirectory()
{
  std::wstring exe(MAX_PATH, L'\0');
  for (;;) {
    DWORD n =
      GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (n == 0) {
      throw std::runtime_error("GetModuleFileNameW failed: Error " +
                               std::to_string(GetLastError()));
    }
    if (n < exe.size()) {
      exe.resize(n);
      return std::filesystem::path(exe).parent_path();
    }
    exe.resize(exe.size() * 2);
  }
}

void PreloadPlugins(std::vector<std::string>& log)
{
  const std::filesystem::path game = GameDirectory();

  // The d3dx9_42 proxy, while a game folder still has it, preloads the same
  // plugins from the same hook, after this (SKSE's hook calls the one it
  // replaced last). Two preloaders would call each Initialize() twice.
  const std::filesystem::path proxy = game / L"d3dx9_42.dll";
  if (GetModuleHandleW(proxy.c_str())) {
    log.push_back("The d3dx9_42.dll plugin preloader is in " +
                  PreloadList::Utf8(game) +
                  " and preloads these plugins itself, so none are "
                  "preloaded here.");
    return;
  }

  const std::filesystem::path plugins = game / L"Data" / L"SKSE" / L"Plugins";
  std::error_code error;
  const std::vector<PreloadList::Plugin> found =
    PreloadList::Find(plugins, error);
  if (error) {
    log.push_back("Could not read " + PreloadList::Utf8(plugins) + ": " +
                  error.message());
    return;
  }
  if (found.empty()) {
    log.push_back("No plugin in " + PreloadList::Utf8(plugins) +
                  " asks to be preloaded.");
    return;
  }

  for (const PreloadList::Plugin& plugin : found) {
    const std::string& name = plugin.name;
    const std::filesystem::path& dll = plugin.dll;
    if (GetModuleHandleW(dll.c_str())) {
      log.push_back(name +
                    ".dll was already loaded, so it is not "
                    "initialized a second time.");
      continue;
    }
    HMODULE module = LoadLibraryW(dll.c_str());
    if (!module) {
      log.push_back(name + ".dll could not be loaded: Error " +
                    std::to_string(GetLastError()));
      continue;
    }
    auto initialize = reinterpret_cast<PreloadInitialize>(
      GetProcAddress(module, "Initialize"));
    if (!initialize) {
      log.push_back(name + ".dll preloaded (it has no Initialize).");
      continue;
    }
    if (CallInitialize(initialize)) {
      log.push_back(name + ".dll preloaded and its Initialize() called.");
    } else {
      log.push_back(name + ".dll's Initialize() crashed.");
      MessageBoxA(0,
                  (name +
                   ".dll crashed while it was preloaded. Send "
                   "SkyrimPlatformPreload.log from Documents\\My "
                   "Games\\Skyrim Special Edition\\SKSE to the "
                   "Discord.")
                    .c_str(),
                  "SkyrimPlatform", MB_ICONERROR);
    }
  }
}

void WritePreloadLog(const std::vector<std::string>& log)
{
  std::optional<std::filesystem::path> dir = SKSE::log::log_directory();
  if (!dir) {
    return;
  }
  std::ofstream out(*dir / "SkyrimPlatformPreload.log", std::ios::trunc);
  for (const std::string& line : log) {
    out << line << '\n';
  }
}

}

extern "C" {

DLLEXPORT uint32_t SkyrimPlatform_IpcSubscribe(const char* systemName,
                                               IpcMessageCallback callback,
                                               void* state)
{
  return PlatformImplInterface::GetSingleton().IpcSubscribe(systemName,
                                                            callback, state);
}

DLLEXPORT void SkyrimPlatform_IpcUnsubscribe(uint32_t subscriptionId)
{
  return PlatformImplInterface::GetSingleton().IpcUnsubscribe(subscriptionId);
}

DLLEXPORT void SkyrimPlatform_IpcSend(const char* systemName,
                                      const uint8_t* data, uint32_t length)
{
  return PlatformImplInterface::GetSingleton().IpcSend(systemName, data,
                                                       length);
}

// SKSE calls this from its preload phase, which only exists when SKSE
// started the game. It returns true whatever happened: SKSE unloads a plugin
// whose preload returns false, and SkyrimPlatform has to load later either
// way. What happened is in SkyrimPlatformPreload.log.
DLLEXPORT bool SKSEPlugin_Preload(void*)
{
  std::vector<std::string> log;
  try {
    PreloadPlugins(log);
  } catch (std::exception& e) {
    log.push_back(std::string("Preloading stopped: ") + e.what());
  }
  WritePreloadLog(log);
  return true;
}

DLLEXPORT bool SKSEPlugin_Load(void* skse)
{
  try {
    return PlatformImplInterface::GetSingleton().Load(skse);
  } catch (std::exception& e) {
    MessageBoxA(0, e.what(), "Fatal (SkyrimPlatform)", MB_ICONERROR);
    return false;
  }
}
}
