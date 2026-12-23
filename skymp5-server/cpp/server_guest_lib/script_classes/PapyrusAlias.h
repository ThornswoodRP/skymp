#pragma once
#include "IPapyrusClass.h"

class AliasGameObject;

// THORNSWOOD (Thornswood #8191). The natives of a quest's aliases
// (Quests.h): Alias, ReferenceAlias and LocationAlias. The server had no
// alias objects and none of these.
class PapyrusAliasBase
{
public:
  static AliasGameObject* AliasOf(const VarValue& self);
};

class PapyrusAlias final
  : public IPapyrusClass<PapyrusAlias>
  , public PapyrusAliasBase
{
public:
  const char* GetName() override { return "Alias"; }

  VarValue GetOwningQuest(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetName_(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetID(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RegisterForSingleUpdate(VarValue self,
                                   const std::vector<VarValue>& arguments);
  VarValue RegisterForUpdate(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue UnregisterForUpdate(VarValue self,
                               const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};

class PapyrusReferenceAlias final
  : public IPapyrusClass<PapyrusReferenceAlias>
  , public PapyrusAliasBase
{
public:
  const char* GetName() override { return "ReferenceAlias"; }

  VarValue GetReference(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetActorReference(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue ForceRefTo(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Clear(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};

class PapyrusLocationAlias final
  : public IPapyrusClass<PapyrusLocationAlias>
  , public PapyrusAliasBase
{
public:
  const char* GetName() override { return "LocationAlias"; }

  VarValue GetLocation(VarValue self, const std::vector<VarValue>& arguments);
  VarValue ForceLocationTo(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue Clear(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
