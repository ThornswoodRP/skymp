#include "EventsApi.h"
#include "EventManager.h"
#include "ExceptionPrinter.h"
#include "Handler.h"
#include "Hook.h"
#include "HookPattern.h"
#include "HooksStorage.h"
#include "IPC.h"
#include "InvalidArgumentException.h"
#include "JsUtils.h"
#include "NullPointerException.h"
#include "ScopedTask.h"
#include "SkyrimPlatform.h"
#include "ThreadPoolWrapper.h"

namespace {
// The two hooks. Game threads read them while the script thread may replace
// them (EventsApi::Clear), so each reader takes its own reference first.
std::shared_ptr<Hook> NewSendAnimationEventHook()
{
  return std::make_shared<Hook>("sendAnimationEvent", "animEventName",
                                "animationSucceeded");
}

std::shared_ptr<Hook> NewSendPapyrusEventHook()
{
  return std::make_shared<Hook>("sendPapyrusEvent", "papyrusEventName",
                                std::nullopt);
}

std::atomic<std::shared_ptr<Hook>> g_sendAnimationEvent{
  NewSendAnimationEventHook()
};
std::atomic<std::shared_ptr<Hook>> g_sendPapyrusEvent{
  NewSendPapyrusEventHook()
};
}

void EventsApi::SendEvent(const char* eventName,
                          const std::vector<Napi::Value>& arguments)
{
  auto manager = EventManager::GetSingleton();

  const CallbackObjMap& cbObjMap = manager->GetCallbackObjMap(eventName);

  // TODO: use container with pre-allocated space
  // Global vars aren't helpful, because SendEvent can be made recursive in the
  // future.
  std::vector<uintptr_t> callbacksToUnsubscribe;
  std::vector<CallbackObject> callbacksToCall;

  // 1. Collect all callbacks and remember "runOnce" callbacks
  for (const auto& [uid, cb] : cbObjMap) {
    callbacksToCall.push_back(cb);
    if (cb.runOnce) {
      callbacksToUnsubscribe.push_back(uid);
    }
  }

  // 2. Make sure that "runOnce" callbacks will never be called again
  for (uintptr_t uid : callbacksToUnsubscribe) {
    manager->Unsubscribe(uid, eventName);
  }

  // 3. Finally, call the callbacks
  for (CallbackObject& cb : callbacksToCall) {
    try {
      Napi::Function callback = cb.callback->Value().As<Napi::Function>();
      callback.Call(arguments);
    } catch (const std::exception& e) {
      const char* method = cb.runOnce ? "once" : "on";
      std::string what = e.what();
      logger::error("{}('{}'): {}", method, eventName, what);

      // We still write to the game console as we were doing before spdlog
      // integration. When I write something wrong when coding skymp5-client I
      // expect to see errors in game console
      ExceptionPrinter::Print(e);
    }
  }

  // You may want to optimize it. Feel free to. But remember that changing
  // order of those three steps may and WILL break user code like:
  //
  // sp.on("tick", () => {
  //   sp.once("tick", () => {
  //     sp.once("tick", () => {
  // // ...
}

void EventsApi::Clear()
{
  for (auto* hook : { &g_sendAnimationEvent, &g_sendPapyrusEvent }) {
    auto old = hook->exchange(hook == &g_sendAnimationEvent
                                ? NewSendAnimationEventHook()
                                : NewSendPapyrusEventHook());
    old->ReleaseHandlers();
  }
  HooksStorage::GetSingleton().Clear();

  EventManager::GetSingleton()->ClearCallbacks();
}

void EventsApi::SendAnimationEventEnter(uint32_t selfId,
                                        std::string& animEventName) noexcept
{
  g_sendAnimationEvent.load()->Enter(selfId, animEventName);
}

void EventsApi::SendAnimationEventLeave(bool animationSucceeded) noexcept
{
  g_sendAnimationEvent.load()->Leave(animationSucceeded);
}

void EventsApi::SendPapyrusEventEnter(uint32_t selfId,
                                      std::string& papyrusEventName) noexcept
{
  g_sendPapyrusEvent.load()->Enter(selfId, papyrusEventName);
}

void EventsApi::SendPapyrusEventLeave() noexcept
{
  g_sendPapyrusEvent.load()->Leave(true);
}

namespace {
// hooks.<name>.add(scriptOrHandler, [minSelfId], [maxSelfId], [pattern])
//  - a string is a hook script: it runs on the game thread that sent the
//    event and may change or blank it (QuickJSHookEngine.h says what it gets);
//  - an object with enter/leave is a handler: it is told on this thread after
//    the game finished the event, and changes nothing in it.
Napi::Value CreateHookApi(Napi::Env env, std::shared_ptr<Hook> hookInfo)
{
  auto hook = Napi::Object::New(env);
  hook.Set(
    "add",
    Napi::Function::New(env, [hookInfo](const Napi::CallbackInfo& info) {
      HookFilter filter;
      if (info[1].IsNumber()) {
        filter.minSelfId = NapiHelper::ExtractDouble(info[1], "minSelfId");
      }
      if (info[2].IsNumber()) {
        filter.maxSelfId = NapiHelper::ExtractDouble(info[2], "maxSelfId");
      }
      if (info[3].IsString()) {
        auto s = NapiHelper::ExtractString(info[3], "pattern");
        filter.pattern = HookPattern::Parse(s);
      }

      uint32_t id;
      if (info[0].IsString()) {
        auto source = NapiHelper::ExtractString(info[0], "source");
        id = hookInfo->AddScript(source, std::move(filter));
      } else {
        auto handlerObj = NapiHelper::ExtractObject(info[0], "handlerObj");
        id = hookInfo->AddHandler(std::make_shared<Handler>(handlerObj),
                                  std::move(filter));
      }
      return Napi::Number::New(info.Env(), id);
    }));

  hook.Set(
    "remove",
    Napi::Function::New(env, [hookInfo](const Napi::CallbackInfo& info) {
      uint32_t toRemove = NapiHelper::ExtractUInt32(info[0], "toRemove");
      hookInfo->Remove(toRemove);
      return info.Env().Undefined();
    }));
  return hook;
}

Napi::Value StorageValueToNapi(Napi::Env env, const HooksStorage::Value& val)
{
  if (std::holds_alternative<bool>(val)) {
    return Napi::Boolean::New(env, std::get<bool>(val));
  }
  if (std::holds_alternative<double>(val)) {
    return Napi::Number::New(env, std::get<double>(val));
  }
  if (std::holds_alternative<std::string>(val)) {
    return Napi::String::New(env, std::get<std::string>(val));
  }
  return env.Undefined();
}

HooksStorage::Value NapiToStorageValue(const Napi::Value& val)
{
  if (val.IsBoolean()) {
    return val.As<Napi::Boolean>().Value();
  }
  if (val.IsNumber()) {
    return val.As<Napi::Number>().DoubleValue();
  }
  if (val.IsString()) {
    return val.As<Napi::String>().Utf8Value();
  }
  return std::monostate{};
}
}

Napi::Value EventsApi::GetHooks(Napi::Env env)
{
  auto res = Napi::Object::New(env);
  for (auto hook :
       { g_sendAnimationEvent.load(), g_sendPapyrusEvent.load() }) {
    res.Set(hook->GetName(), CreateHookApi(env, hook));
  }
  return res;
}

// sp.hooksStorage: what the client tells its hook scripts, and they tell it
// (HooksStorage.h). Booleans, numbers and strings; anything else erases.
Napi::Value EventsApi::GetHooksStorage(Napi::Env env)
{
  auto obj = Napi::Object::New(env);
  obj.Set("get", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            return StorageValueToNapi(info.Env(),
                                      HooksStorage::GetSingleton().Get(key));
          }));
  obj.Set("set", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            HooksStorage::GetSingleton().Set(key, NapiToStorageValue(info[1]));
            return info.Env().Undefined();
          }));
  obj.Set("has", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            return Napi::Boolean::New(info.Env(),
                                      HooksStorage::GetSingleton().Has(key));
          }));
  obj.Set("erase",
          Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            HooksStorage::GetSingleton().Erase(key);
            return info.Env().Undefined();
          }));
  obj.Set("add", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            double delta = info[1].IsNumber()
              ? info[1].As<Napi::Number>().DoubleValue()
              : 1.0;
            return Napi::Number::New(
              info.Env(), HooksStorage::GetSingleton().Add(key, delta));
          }));
  obj.Set("take", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            return Napi::Boolean::New(info.Env(),
                                      HooksStorage::GetSingleton().Take(key));
          }));
  obj.Set("append",
          Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            auto text = NapiHelper::ExtractString(info[1], "text");
            HooksStorage::GetSingleton().Append(key, text);
            return info.Env().Undefined();
          }));
  obj.Set("pop", Napi::Function::New(env, [](const Napi::CallbackInfo& info) {
            auto key = NapiHelper::ExtractString(info[0], "key");
            return StorageValueToNapi(info.Env(),
                                      HooksStorage::GetSingleton().Pop(key));
          }));
  return obj;
}

namespace {
Napi::Value Subscribe(const Napi::CallbackInfo& info, bool runOnce = false)
{
  auto eventName = NapiHelper::ExtractString(info[0], "eventName");
  auto callback = NapiHelper::ExtractFunction(info[1], "callback");

  std::shared_ptr<Napi::Reference<Napi::Function>> callbackRef;
  callbackRef.reset(
    new Napi::Reference<Napi::Function>(Napi::Persistent(callback)));

  auto handle =
    EventManager::GetSingleton()->Subscribe(eventName, callbackRef, runOnce);

  auto obj = Napi::Object::New(info.Env());
  AddObjProperty(&obj, "uid", handle->uid);
  AddObjProperty(&obj, "eventName", handle->eventName);

  return obj;
}
}

Napi::Value EventsApi::On(const Napi::CallbackInfo& info)
{
  return Subscribe(info);
}

Napi::Value EventsApi::Once(const Napi::CallbackInfo& info)
{
  return Subscribe(info, true);
}

Napi::Value EventsApi::Unsubscribe(const Napi::CallbackInfo& info)
{
  auto obj = NapiHelper::ExtractObject(info[0], "obj");
  auto eventName =
    NapiHelper::ExtractString(obj.Get("eventName"), "obj.eventName");
  auto uid = NapiHelper::ExtractUInt32(obj.Get("uid"), "obj.uid");
  EventManager::GetSingleton()->Unsubscribe(uid, eventName);
  return info.Env().Undefined();
}

Napi::Value EventsApi::SendIpcMessage(const Napi::CallbackInfo& info)
{
  Napi::Env env = info.Env();

  std::string targetSystemName =
    NapiHelper::ExtractString(info[0], "targetSystemName");
  Napi::ArrayBuffer messageBuffer =
    NapiHelper::ExtractArrayBuffer(info[1], "message");

  void* message = messageBuffer.Data();
  size_t messageLength = messageBuffer.ByteLength();

  if (!message) {
    throw std::runtime_error(
      "sendIpcMessage expects a valid ArrayBuffer instance");
  }

  if (messageLength == 0) {
    throw std::runtime_error(
      "sendIpcMessage expects an ArrayBuffer of length > 0");
  }

  IPC::Call(targetSystemName, reinterpret_cast<uint8_t*>(message),
            messageLength);

  return env.Undefined();
}
