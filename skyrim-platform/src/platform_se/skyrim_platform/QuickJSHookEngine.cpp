#include "QuickJSHookEngine.h"
#include "HooksStorage.h"
#include <cstdint>
#include <map>
#include <quickjs.h>
#include <string>
#include <unordered_map>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <Windows.h>
#  include <intrin.h>
#else
#  include <pthread.h>
#endif

namespace {

// The lowest address of the calling thread's stack, read once a thread: a
// thread's stack does not move.
uintptr_t StackFloor()
{
  thread_local const uintptr_t floor = [] {
#ifdef _WIN32
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    return static_cast<uintptr_t>(low);
#else
    pthread_attr_t attr;
    void* addr = nullptr;
    size_t size = 0;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
      pthread_attr_getstack(&attr, &addr, &size);
      pthread_attr_destroy(&attr);
    }
    return reinterpret_cast<uintptr_t>(addr);
#endif
  }();
  return floor;
}

// Where the calling thread's stack is now, read the way QuickJS reads it
// (a local's address can be elsewhere when a sanitizer moves locals).
uintptr_t StackPointer()
{
#ifdef _MSC_VER
  return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
#else
  return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#endif
}

// Kept free below the deepest a script may go: the C code a script calls
// between QuickJS's own checks (a native, a regular expression, JSON) and
// the system's guard pages run there.
constexpr uintptr_t kStackKeptFree = 64 * 1024;

std::string TakeException(JSContext* ctx)
{
  JSValue exception = JS_GetException(ctx);
  const char* str = JS_ToCString(ctx, exception);
  std::string result = str ? str : "(unknown error)";
  JS_FreeCString(ctx, str);

  if (JS_IsError(exception)) {
    JSValue stack = JS_GetPropertyStr(ctx, exception, "stack");
    if (JS_IsString(stack)) {
      const char* stackStr = JS_ToCString(ctx, stack);
      if (stackStr) {
        result += "\n";
        result += stackStr;
        JS_FreeCString(ctx, stackStr);
      }
    }
    JS_FreeValue(ctx, stack);
  }

  JS_FreeValue(ctx, exception);
  return result;
}

JSValue StorageValueToJS(JSContext* ctx, const HooksStorage::Value& val)
{
  if (std::holds_alternative<bool>(val)) {
    return JS_NewBool(ctx, std::get<bool>(val));
  }
  if (std::holds_alternative<double>(val)) {
    return JS_NewFloat64(ctx, std::get<double>(val));
  }
  if (std::holds_alternative<std::string>(val)) {
    const auto& s = std::get<std::string>(val);
    return JS_NewStringLen(ctx, s.data(), s.size());
  }
  return JS_UNDEFINED;
}

// Booleans, numbers and strings are kept; anything else (undefined, null,
// objects) erases the key, as HooksStorage::Set does with an empty value.
HooksStorage::Value JSToStorageValue(JSContext* ctx, JSValueConst val)
{
  if (JS_IsBool(val)) {
    return JS_ToBool(ctx, val) > 0;
  }
  if (JS_IsNumber(val)) {
    double d = 0;
    JS_ToFloat64(ctx, &d, val);
    return d;
  }
  if (JS_IsString(val)) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, val);
    std::string result = s ? std::string(s, len) : std::string();
    JS_FreeCString(ctx, s);
    return result;
  }
  return std::monostate{};
}

bool KeyOf(JSContext* ctx, int argc, JSValueConst* argv, std::string& key)
{
  if (argc < 1) {
    return false;
  }
  size_t len = 0;
  const char* s = JS_ToCStringLen(ctx, &len, argv[0]);
  if (!s) {
    return false;
  }
  key.assign(s, len);
  JS_FreeCString(ctx, s);
  return true;
}

JSValue StorageGet(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_UNDEFINED;
  }
  return StorageValueToJS(ctx, HooksStorage::GetSingleton().Get(key));
}

JSValue StorageSet(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_UNDEFINED;
  }
  HooksStorage::GetSingleton().Set(
    key, argc >= 2 ? JSToStorageValue(ctx, argv[1]) : std::monostate{});
  return JS_UNDEFINED;
}

JSValue StorageHas(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_FALSE;
  }
  return JS_NewBool(ctx, HooksStorage::GetSingleton().Has(key));
}

JSValue StorageErase(JSContext* ctx, JSValueConst, int argc,
                     JSValueConst* argv)
{
  std::string key;
  if (KeyOf(ctx, argc, argv, key)) {
    HooksStorage::GetSingleton().Erase(key);
  }
  return JS_UNDEFINED;
}

JSValue StorageAdd(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_UNDEFINED;
  }
  double delta = 1;
  if (argc >= 2 && JS_IsNumber(argv[1])) {
    JS_ToFloat64(ctx, &delta, argv[1]);
  }
  return JS_NewFloat64(ctx, HooksStorage::GetSingleton().Add(key, delta));
}

JSValue StorageTake(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_FALSE;
  }
  return JS_NewBool(ctx, HooksStorage::GetSingleton().Take(key));
}

JSValue StorageAppend(JSContext* ctx, JSValueConst, int argc,
                      JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key) || argc < 2) {
    return JS_UNDEFINED;
  }
  size_t len = 0;
  const char* s = JS_ToCStringLen(ctx, &len, argv[1]);
  if (!s) {
    return JS_UNDEFINED;
  }
  HooksStorage::GetSingleton().Append(key, std::string(s, len));
  JS_FreeCString(ctx, s);
  return JS_UNDEFINED;
}

JSValue StoragePop(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
{
  std::string key;
  if (!KeyOf(ctx, argc, argv, key)) {
    return JS_UNDEFINED;
  }
  return StorageValueToJS(ctx, HooksStorage::GetSingleton().Pop(key));
}

void InstallHooksStorage(JSContext* ctx)
{
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue storage = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, storage, "get",
                    JS_NewCFunction(ctx, StorageGet, "get", 1));
  JS_SetPropertyStr(ctx, storage, "set",
                    JS_NewCFunction(ctx, StorageSet, "set", 2));
  JS_SetPropertyStr(ctx, storage, "has",
                    JS_NewCFunction(ctx, StorageHas, "has", 1));
  JS_SetPropertyStr(ctx, storage, "erase",
                    JS_NewCFunction(ctx, StorageErase, "erase", 1));
  JS_SetPropertyStr(ctx, storage, "add",
                    JS_NewCFunction(ctx, StorageAdd, "add", 2));
  JS_SetPropertyStr(ctx, storage, "take",
                    JS_NewCFunction(ctx, StorageTake, "take", 1));
  JS_SetPropertyStr(ctx, storage, "append",
                    JS_NewCFunction(ctx, StorageAppend, "append", 2));
  JS_SetPropertyStr(ctx, storage, "pop",
                    JS_NewCFunction(ctx, StoragePop, "pop", 1));
  JS_SetPropertyStr(ctx, global, "hooksStorage", storage);
  JS_FreeValue(ctx, global);
}

}

struct QuickJSHookEngine::Impl
{
  JSRuntime* rt = nullptr;
  JSContext* ctx = nullptr;
  JSValue mapConstructor = JS_UNDEFINED;

  std::string eventNameVariableName;
  std::optional<std::string> succeededVariableName;

  struct Script
  {
    JSValue enter = JS_UNDEFINED;
    JSValue leave = JS_UNDEFINED;
  };
  std::map<uint32_t, Script> scripts;
  uint32_t nextScriptId = 1;

  std::unordered_map<uint64_t, JSValue> keptContexts;
  uint64_t nextToken = 1;

  // A hook runs on whichever game thread sent the event, and QuickJS checks
  // its stack against the thread it last saw. Its own limit is a size below
  // where it was last told the stack starts (1 MB by default), which is all
  // of a Windows thread's stack and more than the rest of it once the game
  // is some way down: a script that recursed too far ran the thread out of
  // stack before QuickJS said so. So the limit is this thread's own stack,
  // down to kStackKeptFree above its floor, wherever this call is on it; a
  // nested event on the same thread gets the same floor.
  void OnThisThread()
  {
    JS_UpdateStackTop(rt);
    const uintptr_t sp = StackPointer();
    const uintptr_t floor = StackFloor();
    // 1 when there is no room at all: QuickJS reads 0 as no limit.
    const uintptr_t room =
      floor && sp > floor + kStackKeptFree ? sp - floor - kStackKeptFree : 1;
    JS_SetMaxStackSize(rt, room);
  }
};

QuickJSHookEngine::QuickJSHookEngine(
  std::string eventNameVariableName,
  std::optional<std::string> succeededVariableName)
  : pImpl(std::make_unique<Impl>())
{
  pImpl->eventNameVariableName = std::move(eventNameVariableName);
  pImpl->succeededVariableName = std::move(succeededVariableName);
  pImpl->rt = JS_NewRuntime();
  pImpl->ctx = JS_NewContext(pImpl->rt);

  InstallHooksStorage(pImpl->ctx);

  JSValue global = JS_GetGlobalObject(pImpl->ctx);
  pImpl->mapConstructor = JS_GetPropertyStr(pImpl->ctx, global, "Map");
  JS_FreeValue(pImpl->ctx, global);
}

QuickJSHookEngine::~QuickJSHookEngine()
{
  JSContext* ctx = pImpl->ctx;
  for (auto& [token, value] : pImpl->keptContexts) {
    JS_FreeValue(ctx, value);
  }
  pImpl->keptContexts.clear();
  for (auto& [id, script] : pImpl->scripts) {
    JS_FreeValue(ctx, script.enter);
    JS_FreeValue(ctx, script.leave);
  }
  pImpl->scripts.clear();
  JS_FreeValue(ctx, pImpl->mapConstructor);
  JS_FreeContext(ctx);
  JS_FreeRuntime(pImpl->rt);
}

uint32_t QuickJSHookEngine::Compile(const std::string& source,
                                    const std::string& filename,
                                    std::string& outError)
{
  pImpl->OnThisThread();
  JSContext* ctx = pImpl->ctx;

  // The source runs inside its own function, so what it declares stays its
  // own and lives as long as the script does.
  std::string wrapped = "(function () {\n" + source +
    "\n;return [typeof enter === 'function' ? enter : undefined, "
    "typeof leave === 'function' ? leave : undefined];\n})()";

  JSValue result = JS_Eval(ctx, wrapped.c_str(), wrapped.size(),
                           filename.c_str(), JS_EVAL_TYPE_GLOBAL);
  if (JS_IsException(result)) {
    outError = TakeException(ctx);
    return 0;
  }

  Impl::Script script;
  script.enter = JS_GetPropertyUint32(ctx, result, 0);
  script.leave = JS_GetPropertyUint32(ctx, result, 1);
  JS_FreeValue(ctx, result);

  if (!JS_IsFunction(ctx, script.enter) && !JS_IsFunction(ctx, script.leave)) {
    JS_FreeValue(ctx, script.enter);
    JS_FreeValue(ctx, script.leave);
    outError = "A hook script must define enter(ctx), leave(ctx) or both";
    return 0;
  }

  uint32_t id = pImpl->nextScriptId++;
  pImpl->scripts[id] = script;
  return id;
}

void QuickJSHookEngine::Remove(uint32_t scriptId)
{
  auto it = pImpl->scripts.find(scriptId);
  if (it == pImpl->scripts.end()) {
    return;
  }
  JS_FreeValue(pImpl->ctx, it->second.enter);
  JS_FreeValue(pImpl->ctx, it->second.leave);
  pImpl->scripts.erase(it);
}

bool QuickJSHookEngine::RunEnter(uint32_t scriptId, uint32_t selfId,
                                 std::string& eventName,
                                 std::optional<uint64_t>& outToken,
                                 std::string& outError)
{
  outToken.reset();

  auto it = pImpl->scripts.find(scriptId);
  if (it == pImpl->scripts.end()) {
    outError = "No hook script " + std::to_string(scriptId);
    return false;
  }

  pImpl->OnThisThread();
  JSContext* ctx = pImpl->ctx;
  const auto& script = it->second;
  const char* nameKey = pImpl->eventNameVariableName.c_str();

  JSValue ctxObj = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, ctxObj, "selfId",
                    JS_NewFloat64(ctx, static_cast<double>(selfId)));
  JS_SetPropertyStr(ctx, ctxObj, nameKey,
                    JS_NewStringLen(ctx, eventName.data(), eventName.size()));
  JS_SetPropertyStr(
    ctx, ctxObj, "storage",
    JS_CallConstructor(ctx, pImpl->mapConstructor, 0, nullptr));

  bool ok = true;
  if (JS_IsFunction(ctx, script.enter)) {
    JSValue ret = JS_Call(ctx, script.enter, JS_UNDEFINED, 1, &ctxObj);
    if (JS_IsException(ret)) {
      outError = TakeException(ctx);
      ok = false;
    }
    JS_FreeValue(ctx, ret);

    // A script that threw changes nothing, as a handler that threw never did.
    JSValue name = ok ? JS_GetPropertyStr(ctx, ctxObj, nameKey) : JS_UNDEFINED;
    if (JS_IsString(name)) {
      size_t len = 0;
      const char* s = JS_ToCStringLen(ctx, &len, name);
      if (s) {
        eventName.assign(s, len);
        JS_FreeCString(ctx, s);
      }
    }
    JS_FreeValue(ctx, name);
  }

  if (JS_IsFunction(ctx, script.leave)) {
    uint64_t token = pImpl->nextToken++;
    pImpl->keptContexts[token] = ctxObj;
    outToken = token;
  } else {
    JS_FreeValue(ctx, ctxObj);
  }
  return ok;
}

bool QuickJSHookEngine::RunLeave(uint32_t scriptId, uint64_t token,
                                 bool succeeded, std::string& outError)
{
  auto kept = pImpl->keptContexts.find(token);
  if (kept == pImpl->keptContexts.end()) {
    outError = "No kept hook context " + std::to_string(token);
    return false;
  }
  JSValue ctxObj = kept->second;
  pImpl->keptContexts.erase(kept);

  pImpl->OnThisThread();
  JSContext* ctx = pImpl->ctx;

  bool ok = true;
  auto it = pImpl->scripts.find(scriptId);
  if (it != pImpl->scripts.end() && JS_IsFunction(ctx, it->second.leave)) {
    if (pImpl->succeededVariableName) {
      JS_SetPropertyStr(ctx, ctxObj, pImpl->succeededVariableName->c_str(),
                        JS_NewBool(ctx, succeeded));
    }
    JSValue ret = JS_Call(ctx, it->second.leave, JS_UNDEFINED, 1, &ctxObj);
    if (JS_IsException(ret)) {
      outError = TakeException(ctx);
      ok = false;
    }
    JS_FreeValue(ctx, ret);
  }

  JS_FreeValue(ctx, ctxObj);
  return ok;
}

void QuickJSHookEngine::DropContext(uint64_t token)
{
  auto kept = pImpl->keptContexts.find(token);
  if (kept == pImpl->keptContexts.end()) {
    return;
  }
  JS_FreeValue(pImpl->ctx, kept->second);
  pImpl->keptContexts.erase(kept);
}

size_t QuickJSHookEngine::CountScripts() const
{
  return pImpl->scripts.size();
}

size_t QuickJSHookEngine::CountKeptContexts() const
{
  return pImpl->keptContexts.size();
}
