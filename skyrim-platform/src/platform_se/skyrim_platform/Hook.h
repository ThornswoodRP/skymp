#pragma once
#include "HookCore.h"
#include <map>
#include <memory>

class Handler;

// One game hook as the client's scripts see it (sp.hooks.<name>). HookCore
// is what runs on the game threads; this adds the handlers, which live on the
// script thread (Thornswood #9057).
class Hook : public std::enable_shared_from_this<Hook>
{
public:
  Hook(std::string hookName_, std::string eventNameVariableName_,
       std::optional<std::string> succeededVariableName_);

  // Script thread only.
  uint32_t AddScript(const std::string& source, HookFilter filter);
  uint32_t AddHandler(const std::shared_ptr<Handler>& handler,
                      HookFilter filter);
  void Remove(uint32_t id);

  // Script thread only: lets go of every handler here, so none is ever
  // released on a game thread that still holds this hook (EventsApi::Clear).
  void ReleaseHandlers();

  std::string GetName() const;

  // Game threads. Neither waits for the script thread.
  void Enter(uint32_t selfId, std::string& eventName);
  void Leave(bool succeeded);

private:
  void Tell(Napi::Env env, const HookCore::Finished& finished);

  HookCore core;
  std::map<uint32_t, std::shared_ptr<Handler>> handlers;
};
