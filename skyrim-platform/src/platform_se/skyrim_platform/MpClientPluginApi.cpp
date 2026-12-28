#include "MpClientPluginApi.h"
#include "MountApi.h"
#include "GameplayMenuUnpaused.h"
#include "MagicApi.h"
#include <chrono>
#include <memory>

namespace {
const char* GetPacketTypeName(int32_t type)
{
  switch (type) {
    case 0:
      return "message";
    case 1:
      return "disconnect";
    case 2:
      return "connectionAccepted";
    case 3:
      return "connectionFailed";
    case 4:
      return "connectionDenied";
    default:
      return "";
  }
}

class MpClientPlugin
{
public:
  MpClientPlugin()
  {
    hModule = LoadLibraryA("Data/SKSE/Plugins/MpClientPlugin.dll");
    if (!hModule) {
      throw std::runtime_error("Unable to load MpClientPlugin, error code " +
                               std::to_string(GetLastError()));
    }
  }

  void* GetFunction(const char* funcName)
  {
    auto addr = GetProcAddress(hModule, funcName);
    if (!addr) {
      throw std::runtime_error(
        "Unable to find function with name '" + std::string(funcName) +
        "' in MpClientPlugin, error code " + std::to_string(GetLastError()));
    }
    return addr;
  }

  HMODULE hModule = nullptr;
};

std::unique_ptr<MpClientPlugin>& MpClientPluginInstance()
{
  static std::unique_ptr<MpClientPlugin> instance;
  return instance;
}

MpClientPlugin* GetMpClientPlugin()
{
  auto& instance = MpClientPluginInstance();
  if (!instance) {
    instance = std::make_unique<MpClientPlugin>();
  }
  return instance.get();
}
}

// THORNSWOOD (Thornswood #7686). Quitting from Skyrim's own menu (or the
// console, or Debug.QuitGame) ended the process with the client still open:
// the goodbye is said only by DestroyClient (fork #204), and only the front's
// own close buttons called it before they asked the engine to exit. The
// client's state in MpClientPlugin.dll is never destroyed on purpose (its
// main.cpp: RakPeer hangs when torn down at DLL detach, after the process has
// killed RakNet's threads), so nothing else ever told the server. It held the
// game until its 60 s timeout (27 Nov, main: 53 to 57 s after each close),
// and a pick from the same account in that minute was refused as a second
// game. The game's main is where every way of quitting ends, while RakNet's
// threads still run, so the connection is closed there, once, for all of
// them. A plugin that was never loaded had no client to close.
//
// Thornswood #8957: the game's main is NOT where every way of quitting ends.
// No session on 13 Dec 2026 logged the line below while it ran from EndMain,
// and every quit from Skyrim itself was timed out by the server, so the game
// ends its process without its WinMain returning. ProcessEndHook.h says why
// this now runs at the entry of ExitProcess or TerminateProcess instead.
void MpClientPluginApi::CloseAtGameEnd(const char* how)
{
  auto* plugin = MpClientPluginInstance().get();
  if (!plugin) {
    spdlog::info("game end ({}): no game server client was ever made, "
                 "nothing to close",
                 how);
    return;
  }
  typedef bool (*IsConnected)();
  typedef void (*DestroyClient)();
  auto isConnected = (IsConnected)plugin->GetFunction("IsConnected");
  auto destroyClient = (DestroyClient)plugin->GetFunction("DestroyClient");
  const bool connected = isConnected();
  const auto started = std::chrono::steady_clock::now();
  destroyClient();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started)
                    .count();
  // One round trip when the server took the goodbye; about 500 ms when it
  // did not answer (Networking.cpp, kGoodbyeMs).
  spdlog::info("game end ({}): closed the connection to the game server ({} "
               "when the game ended) in {} ms",
               how, connected ? "connected" : "not connected", ms);
}

Napi::Value MpClientPluginApi::GetVersion(const Napi::CallbackInfo& info)
{
  typedef const char* (*GetVersion)();
  auto f = (GetVersion)GetMpClientPlugin()->GetFunction("MpCommonGetVersion");
  return Napi::String::New(info.Env(), f());
}

Napi::Value MpClientPluginApi::CreateClient(const Napi::CallbackInfo& info)
{
  auto hostName = NapiHelper::ExtractString(info[0], "hostName");
  auto port = NapiHelper::ExtractInt32(info[1], "port");

  if (port < 0 || port > 65535) {
    throw std::runtime_error(std::to_string(port) + " is not a valid port");
  }

  typedef void (*CreateClient)(const char* hostName, uint16_t port);
  auto f = (CreateClient)GetMpClientPlugin()->GetFunction("CreateClient");
  f(hostName.data(), static_cast<uint16_t>(port));
  GameplayMenuUnpaused::RequestClient(true);
  return info.Env().Undefined();
}

Napi::Value MpClientPluginApi::DestroyClient(const Napi::CallbackInfo& info)
{
  typedef void (*DestroyClient)();
  auto f = (DestroyClient)GetMpClientPlugin()->GetFunction("DestroyClient");
  f();
  GameplayMenuUnpaused::RequestClient(false);
  MountApi::ClientClosed();
  MagicApi::ClearSpellcastingRobes();
  return info.Env().Undefined();
}

// Thornswood #9522. The client placed its character in the world by moving
// it, with no save loaded. Thornswood brings a character back from the main
// menu that way (Change character, a dropped connection, the pick after the
// game's own start): the client's update path moves the character there with
// moveRefrToPosition, and no kPostLoadGame follows. Showing the main menu ended
// the live world (GameplayMenuUnpaused's Title), and only a finished load began
// it again, so after any such return every menu paused the game for the rest
// of the session ("live 0", "pauses 1" in a tester's log on Main, 17 Dec).
// An arrival by a move begins the live world the way a finished load does.
Napi::Value MpClientPluginApi::WorldEntered(const Napi::CallbackInfo& info)
{
  GameplayMenuUnpaused::WorldLoaded(true);
  return info.Env().Undefined();
}

Napi::Value MpClientPluginApi::IsConnected(const Napi::CallbackInfo& info)
{
  typedef bool (*IsConnected)();
  auto f = (IsConnected)GetMpClientPlugin()->GetFunction("IsConnected");
  return Napi::Boolean::New(info.Env(), f());
}

Napi::Value MpClientPluginApi::Tick(const Napi::CallbackInfo& info)
{
  auto onPacket = NapiHelper::ExtractFunction(info[0], "onPacket");

  typedef void (*OnPacket)(int32_t type, const char* rawContent, size_t length,
                           const char* error, void* state);
  typedef void (*Tick)(OnPacket onPacket, void* state);

  auto f = (Tick)GetMpClientPlugin()->GetFunction("Tick");
  f(
    [](int32_t type, const char* rawContent, size_t length, const char* error,
       void* state) {
      if (type >= 1 && type <= 4) {
        MagicApi::ClearSpellcastingRobes();
      }
      auto onPacket = reinterpret_cast<Napi::Function*>(state);
      auto env = onPacket->Env();

      Napi::Value rawContentArrayBuffer;

      if (length > 0) {
        rawContentArrayBuffer = Napi::ArrayBuffer::New(env, length);
        memcpy(rawContentArrayBuffer.As<Napi::ArrayBuffer>().Data(),
               rawContent, length);
      } else {
        rawContentArrayBuffer = env.Null();
      }
      onPacket->Call({ Napi::String::New(env, GetPacketTypeName(type)),
                       rawContentArrayBuffer, Napi::String::New(env, error) });
    },
    &onPacket);
  return info.Env().Undefined();
}

Napi::Value MpClientPluginApi::Send(const Napi::CallbackInfo& info)
{
  typedef void (*Send)(const char* jsonContent, bool reliable);

  auto jsonContent = NapiHelper::ExtractString(info[0], "jsonContent");
  auto reliable = NapiHelper::ExtractBoolean(info[1], "reliable");

  auto f = (Send)GetMpClientPlugin()->GetFunction("Send");
  f(jsonContent.data(), reliable);
  return info.Env().Undefined();
}

Napi::Value MpClientPluginApi::SendRaw(const Napi::CallbackInfo& info)
{
  typedef void (*SendRaw)(const void* data, size_t size, bool reliable);

  auto rawContent = NapiHelper::ExtractArrayBuffer(info[0], "rawContent");

  auto data = rawContent.Data();
  auto dataLength = rawContent.ByteLength();

  auto size = NapiHelper::ExtractInt32(info[1], "size");

  if (dataLength != size) {
    throw std::runtime_error("Sizes don't match");
  }

  auto reliable = NapiHelper::ExtractBoolean(info[2], "reliable");

  auto f = (SendRaw)GetMpClientPlugin()->GetFunction("SendRaw");
  f(data, dataLength, reliable);
  return info.Env().Undefined();
}
