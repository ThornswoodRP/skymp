#include "Hook.h"
#include "ExceptionPrinter.h"
#include "Handler.h"
#include "SkyrimPlatform.h"

Handler::Handler(const Napi::Object& handler)
{
  auto e = handler.Get("enter");
  if (e.IsFunction()) {
    enter = Napi::Persistent(e.As<Napi::Function>());
  }
  auto l = handler.Get("leave");
  if (l.IsFunction()) {
    leave = Napi::Persistent(l.As<Napi::Function>());
  }
}

namespace {
// A hook script that threw is said on the script thread, where errors have
// always been printed to the console.
void SayOnScriptThread(const std::string& error)
{
  SkyrimPlatform::GetSingleton()->AddUpdateTask(
    [error](Napi::Env) { throw std::runtime_error(error); });
}
}

Hook::Hook(std::string hookName_, std::string eventNameVariableName_,
           std::optional<std::string> succeededVariableName_)
  : core(std::move(hookName_), std::move(eventNameVariableName_),
         std::move(succeededVariableName_), SayOnScriptThread)
{
}

uint32_t Hook::AddScript(const std::string& source, HookFilter filter)
{
  return core.AddScript(source, std::move(filter));
}

uint32_t Hook::AddHandler(const std::shared_ptr<Handler>& handler,
                          HookFilter filter)
{
  uint32_t id = core.AddObserver(std::move(filter));
  handlers[id] = handler;
  return id;
}

void Hook::Remove(uint32_t id)
{
  core.Remove(id);
  handlers.erase(id);
}

void Hook::ReleaseHandlers()
{
  core.RemoveObservers();
  handlers.clear();
}

std::string Hook::GetName() const
{
  return core.GetName();
}

void Hook::Enter(uint32_t selfId, std::string& eventName)
{
  core.Enter(selfId, eventName);
}

void Hook::Leave(bool succeeded)
{
  auto finished = core.Leave(succeeded);
  if (!finished) {
    return;
  }
  SkyrimPlatform::GetSingleton()->AddUpdateTask(
    [self = shared_from_this(), f = std::move(*finished)](Napi::Env env) {
      self->Tell(env, f);
    });
}

void Hook::Tell(Napi::Env env, const HookCore::Finished& finished)
{
  const auto& nameKey = core.GetEventNameVariableName();
  const auto& succeededKey = core.GetSucceededVariableName();

  for (uint32_t id : finished.observerIds) {
    // Looked up each time: a handler may remove itself or another one.
    auto it = handlers.find(id);
    if (it == handlers.end()) {
      continue;
    }
    std::shared_ptr<Handler> handler = it->second;
    try {
      auto ctx = Napi::Object::New(env);
      ctx.Set("selfId",
              Napi::Number::New(env, static_cast<double>(finished.selfId)));
      ctx.Set(nameKey, Napi::String::New(env, finished.eventName));
      // What the game sent before any hook script changed or blanked it.
      ctx.Set("originalEventName",
              Napi::String::New(env, finished.originalEventName));
      // The handler runs later than the event; this is when it happened.
      ctx.Set("time", Napi::Number::New(env, finished.time));
      ctx.Set("storage", env.Global().Get("Map").As<Napi::Function>().New({}));
      if (handler->enter) {
        handler->enter->Call(env.Undefined(), { ctx });
      }
      if (succeededKey) {
        ctx.Set(*succeededKey, Napi::Boolean::New(env, finished.succeeded));
      }
      if (handler->leave) {
        handler->leave->Call(env.Undefined(), { ctx });
      }
    } catch (const std::exception& e) {
      logger::error("'{}' handler: {}", core.GetName(), e.what());
      ExceptionPrinter::Print(e);
    }
  }
}
