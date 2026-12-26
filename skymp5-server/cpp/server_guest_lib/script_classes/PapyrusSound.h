#pragma once
#include "IPapyrusClass.h"
#include <map>

class MpForm;

class PapyrusSound final : public IPapyrusClass<PapyrusSound>
{
public:
  const char* GetName() override { return "Sound"; }

  VarValue Play(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

  VarValue StopInstance(VarValue self, const std::vector<VarValue>& arguments);

private:
  struct Listener
  {
    std::weak_ptr<MpForm> form;
    uint64_t runtime;
  };
  // A one-shot has no completion event. Retain only recent playback
  // handles, and never reuse one just because it has fallen out of the list.
  std::map<int32_t, std::vector<Listener>> playing;
  int32_t nextInstance = 1;
};
