#pragma once
#include "LoadTrace.h"
#include "PapyrusTESModPlatform.h"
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
    _threadPool->Push([this] {
      LoadTrace::StartupStep("submitting the first game tick");
      _taskInterface->AddTask(onTick);
    });
  }

private:
  TickHandler()
  {
    _taskInterface = SKSE::GetTaskInterface();
    _threadPool = std::make_shared<ThreadPoolWrapper>();
  }

  const std::function<void()> onTick = [] {
    // Thornswood #7763: the first of these stops the thread sampler.
    LoadTrace::FirstTick();
    SkyrimPlatform::GetSingleton()->PushAndWait([=](Napi::Env env) {
      LoadTrace::StartupStep("the JavaScript environment is ready");
      SkyrimPlatform::GetSingleton()->JsTick(env, false);
      LoadTrace::StartupStep("the JavaScript tick returned");
    });
    LoadTrace::StartupStep("the game finished waiting for the worker");
    TESModPlatform::Update();
    LoadTrace::FirstTickDone();
    TickHandler::GetSingleton()->Update();
  };

  const SKSE::TaskInterface* _taskInterface;
  std::shared_ptr<ThreadPoolWrapper> _threadPool;
};
