#pragma once
#include "LoadTrace.h"
#include "PapyrusTESModPlatform.h"
#include "PlayerMovementLog.h"
#include "SkyrimPlatform.h"
#include "ThreadPoolWrapper.h"

class TickHandler
{
public:
  [[nodiscard]] static TickHandler* GetSingleton()
  {
    static TickHandler singleton;
    return &singleton;
  }

  void Update()
  {
    _threadPool->Push([=] { _taskInterface->AddTask(onTick); });
  }

private:
  TickHandler()
  {
    _taskInterface = SKSE::GetTaskInterface();
    _threadPool = std::make_shared<ThreadPoolWrapper>();
  }

  const std::function<void()> onTick = [] {
    // Thornswood #7763: the first of these ends the start trace.
    LoadTrace::FirstTick();
    SkyrimPlatform::GetSingleton()->PushAndWait([=](Napi::Env env) {
      SkyrimPlatform::GetSingleton()->JsTick(env, false);
    });
    TESModPlatform::Update();
    LogPlayerMovement();
    TickHandler::GetSingleton()->Update();
  };

  const SKSE::TaskInterface* _taskInterface;
  std::shared_ptr<ThreadPoolWrapper> _threadPool;
};
