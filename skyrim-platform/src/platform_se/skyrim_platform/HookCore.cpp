#include "HookCore.h"
#include <stdexcept>
#include <utility>

HookCore::HookCore(std::string hookName_, std::string eventNameVariableName_,
                   std::optional<std::string> succeededVariableName_,
                   ErrorSink onError_)
  : hookName(std::move(hookName_))
  , eventNameVariableName(std::move(eventNameVariableName_))
  , succeededVariableName(std::move(succeededVariableName_))
  , onError(std::move(onError_))
  , engine(eventNameVariableName, succeededVariableName)
{
}

HookCore::~HookCore()
{
  std::lock_guard l(m);
  for (auto& [thread, stack] : frames) {
    for (auto& frame : stack) {
      for (auto& ran : frame.ran) {
        engine.DropContext(ran.token);
      }
    }
  }
  frames.clear();
}

uint32_t HookCore::AddScript(const std::string& source, HookFilter filter)
{
  std::lock_guard l(m);
  std::string error;
  uint32_t engineId = engine.Compile(source, hookName + "_hook", error);
  if (engineId == 0) {
    throw std::runtime_error("'" + hookName +
                             "' hook script did not compile: " + error);
  }
  uint32_t id = nextId++;
  scripts[id] = ScriptEntry{ engineId, std::move(filter) };
  return id;
}

uint32_t HookCore::AddObserver(HookFilter filter)
{
  std::lock_guard l(m);
  uint32_t id = nextId++;
  observers[id] = std::move(filter);
  return id;
}

void HookCore::Remove(uint32_t id)
{
  std::lock_guard l(m);
  observers.erase(id);
  auto it = scripts.find(id);
  if (it != scripts.end()) {
    engine.Remove(it->second.engineId);
    scripts.erase(it);
  }
}

void HookCore::RemoveObservers()
{
  std::lock_guard l(m);
  observers.clear();
}

void HookCore::Enter(uint32_t selfId, std::string& eventName)
{
  std::vector<std::string> errors;
  {
    std::lock_guard l(m);
    Frame frame;
    if (!eventName.empty()) {
      frame.live = true;
      frame.selfId = selfId;
      frame.originalEventName = eventName;
      // Each script is matched against the name as the scripts before it
      // left it, in the order they were added, as handlers always were.
      for (auto& [id, entry] : scripts) {
        if (!entry.filter.Matches(selfId, eventName)) {
          continue;
        }
        std::optional<uint64_t> token;
        std::string error;
        if (!engine.RunEnter(entry.engineId, selfId, eventName, token,
                             error)) {
          errors.push_back("'" + hookName + "' enter: " + error);
        }
        if (token) {
          frame.ran.push_back(Ran{ entry.engineId, *token });
        }
      }
      frame.eventName = eventName;
    }
    frames[std::this_thread::get_id()].push_back(std::move(frame));
  }
  for (auto& error : errors) {
    onError(error);
  }
}

std::optional<HookCore::Finished> HookCore::Leave(bool succeeded)
{
  std::vector<std::string> errors;
  std::optional<Finished> finished;
  {
    std::lock_guard l(m);
    auto it = frames.find(std::this_thread::get_id());
    if (it == frames.end() || it->second.empty()) {
      return std::nullopt;
    }
    Frame frame = std::move(it->second.back());
    it->second.pop_back();
    if (it->second.empty()) {
      frames.erase(it);
    }

    for (auto& ran : frame.ran) {
      std::string error;
      if (!engine.RunLeave(ran.engineId, ran.token, succeeded, error)) {
        errors.push_back("'" + hookName + "' leave: " + error);
      }
    }

    if (frame.live) {
      Finished f;
      for (auto& [id, filter] : observers) {
        if (filter.Matches(frame.selfId, frame.eventName)) {
          f.observerIds.push_back(id);
        }
      }
      if (!f.observerIds.empty()) {
        f.selfId = frame.selfId;
        f.eventName = std::move(frame.eventName);
        f.originalEventName = std::move(frame.originalEventName);
        f.succeeded = succeeded;
        f.time = static_cast<double>(
          std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
        finished = std::move(f);
      }
    }
  }
  for (auto& error : errors) {
    onError(error);
  }
  return finished;
}

size_t HookCore::CountScripts() const
{
  std::lock_guard l(m);
  return engine.CountScripts();
}

size_t HookCore::CountKeptContexts() const
{
  std::lock_guard l(m);
  return engine.CountKeptContexts();
}
