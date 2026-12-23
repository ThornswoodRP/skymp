#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// A small JavaScript engine (QuickJS) that runs hook scripts on the thread
// the game sent the event on (Thornswood #9057, from upstream SkyMP pull
// request 2677). Before this, every hooked game call stopped and waited for
// the client's script thread to run the hook (Hook.cpp, PushAndWait).
//
// A hook script is source text that defines enter(ctx) and/or leave(ctx).
// It runs in its own function scope, so variables it declares at the top keep
// their values from one event to the next. ctx carries selfId, the event name
// under the hook's own name for it (animEventName, papyrusEventName), and
// storage, a Map that lives from enter to leave of one event; leave also gets
// the hook's success flag (animationSucceeded) when the hook has one.
// hooksStorage is the store shared with the client (HooksStorage.h).
//
// Not thread-safe: the owner (HookCore) holds its lock around every call.
class QuickJSHookEngine
{
public:
  QuickJSHookEngine(std::string eventNameVariableName,
                    std::optional<std::string> succeededVariableName);
  ~QuickJSHookEngine();

  QuickJSHookEngine(const QuickJSHookEngine&) = delete;
  QuickJSHookEngine& operator=(const QuickJSHookEngine&) = delete;

  // Runs the source once and keeps its enter and leave. Returns 0 and sets
  // outError when the source does not run or defines neither.
  uint32_t Compile(const std::string& source, const std::string& filename,
                   std::string& outError);

  void Remove(uint32_t scriptId);

  // Runs the script's enter with a new ctx. eventName is read back from ctx
  // afterwards, so a script can change the event or blank it, unless enter
  // threw. When the script has a leave, outToken names the ctx kept for
  // RunLeave. Returns false and sets outError when enter threw (the ctx is
  // still kept, so its leave still runs).
  bool RunEnter(uint32_t scriptId, uint32_t selfId, std::string& eventName,
                std::optional<uint64_t>& outToken, std::string& outError);

  // Runs the script's leave with the ctx its enter had, then frees the ctx.
  bool RunLeave(uint32_t scriptId, uint64_t token, bool succeeded,
                std::string& outError);

  // Frees a kept ctx without running leave.
  void DropContext(uint64_t token);

  size_t CountScripts() const;
  size_t CountKeptContexts() const;

private:
  struct Impl;
  std::unique_ptr<Impl> pImpl;
};
