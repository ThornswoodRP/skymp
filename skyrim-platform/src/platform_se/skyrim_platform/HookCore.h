#pragma once
#include "HookFilter.h"
#include "QuickJSHookEngine.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// What one game hook (sendAnimationEvent, sendPapyrusEvent) does on the game
// threads, with nothing of the client's script engine in it (Thornswood
// #9057).
//
// Before: Hook::Enter and Hook::Leave each pushed the handlers onto the
// client's script thread and waited for it (PushAndWait), so every swing,
// cast, draw or bow shot that sends an animation event stopped the thread
// that sent it until the script thread had finished whatever it was doing.
//
// Now the game thread waits for nobody:
//  - a hook script (source text) runs right there, in this hook's QuickJS
//    engine, and may change or blank the event as before;
//  - a hook handler (an object with enter and leave) is only matched here;
//    Leave hands back which ones matched, and Hook tells them on the script
//    thread afterwards, where they cannot change the event any more.
//
// One lock covers the engine, the filters and the per-thread frames. It is
// held while scripts run, which only other game threads in the same hook and
// adding or removing a script can meet.
class HookCore
{
public:
  using ErrorSink = std::function<void(const std::string&)>;

  HookCore(std::string hookName, std::string eventNameVariableName,
           std::optional<std::string> succeededVariableName,
           ErrorSink onError);
  ~HookCore();

  const std::string& GetName() const { return hookName; }
  const std::string& GetEventNameVariableName() const
  {
    return eventNameVariableName;
  }
  const std::optional<std::string>& GetSucceededVariableName() const
  {
    return succeededVariableName;
  }

  // Throws when the source does not compile or defines neither function.
  uint32_t AddScript(const std::string& source, HookFilter filter);
  uint32_t AddObserver(HookFilter filter);
  void Remove(uint32_t id);
  void RemoveObservers();

  // Game threads. Every Enter is followed by one Leave on the same thread;
  // an event with an empty name (the game sends those too) runs nothing but
  // still keeps the pairing.
  void Enter(uint32_t selfId, std::string& eventName);

  struct Finished
  {
    uint32_t selfId = 0;
    std::string eventName;         // as the game got it, after every script
    std::string originalEventName; // as the game sent it, before any script
    bool succeeded = false;
    double time = 0; // when the game finished it, as Date.now() reads time
    std::vector<uint32_t> observerIds;
  };

  // The finished event when any handler is for it.
  std::optional<Finished> Leave(bool succeeded);

  size_t CountScripts() const;
  size_t CountKeptContexts() const;

private:
  struct ScriptEntry
  {
    uint32_t engineId = 0;
    HookFilter filter;
  };

  struct Ran
  {
    uint32_t engineId = 0;
    uint64_t token = 0;
  };

  struct Frame
  {
    bool live = false;
    uint32_t selfId = 0;
    std::string originalEventName;
    std::string eventName;
    std::vector<Ran> ran;
  };

  const std::string hookName;
  const std::string eventNameVariableName;
  const std::optional<std::string> succeededVariableName;
  const ErrorSink onError;

  mutable std::mutex m;
  QuickJSHookEngine engine;
  std::map<uint32_t, ScriptEntry> scripts;
  std::map<uint32_t, HookFilter> observers;
  uint32_t nextId = 0;
  std::unordered_map<std::thread::id, std::vector<Frame>> frames;
};
