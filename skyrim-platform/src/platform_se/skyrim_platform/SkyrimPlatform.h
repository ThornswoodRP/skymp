#pragma once
// TEMPORARY Thornswood #10724: where a plugin's call into the game goes
#include "NativeCallTimes.h"
// END TEMPORARY Thornswood #10724
#include "TPOverlayService.h"

class SkyrimPlatform
{
public:
  static SkyrimPlatform* GetSingleton();

  void JsTick(Napi::Env env, bool gameFunctionsAvailable);
  void AddTickTask(const std::function<void(Napi::Env env)>& f);
  void AddUpdateTask(const std::function<void(Napi::Env env)>& f);
  void PushAndWait(const std::function<void(Napi::Env env)>& task);
  void Push(const std::function<void(Napi::Env env)>& task);
  void PushToWorkerAndWait(
    RE::BSTSmartPointer<RE::BSScript::IFunction> fPtr,
    const RE::BSTSmartPointer<RE::BSScript::Stack>& stack,
    RE::BSScript::ErrorLogger* logger,
    RE::BSScript::Internal::VirtualMachine* vm,
    RE::BSScript::IFunction::CallResult* ret);
  // TEMPORARY Thornswood #10724: where a plugin's call into the game goes
  // The marks of the call that is being made, set by PushToWorkerAndWait.
  NativeCallTimes::Call& CallMarks();
  // END TEMPORARY Thornswood #10724
  void PrepareWorker();
  void StartWorker();
  void StopWorker();

private:
  SkyrimPlatform();
  struct Impl;
  std::shared_ptr<Impl> pImpl;
};
