#include "PapyrusImageSpaceModifier.h"

VarValue PapyrusImageSpaceModifier::Apply(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return ExecuteSpSnippetAndGetPromise(GetName(), "Apply", compatibilityPolicy,
                                       self, arguments, true);
}

VarValue PapyrusImageSpaceModifier::Remove(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return ExecuteSpSnippetAndGetPromise(
    GetName(), "Remove", compatibilityPolicy, self, arguments, true);
}

void PapyrusImageSpaceModifier::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "Apply", &PapyrusImageSpaceModifier::Apply);
  AddMethod(vm, "Remove", &PapyrusImageSpaceModifier::Remove);
}
