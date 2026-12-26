#pragma once
#include "IPapyrusClass.h"

class WorldState;

class PapyrusLeveledBase : public IPapyrusClass<PapyrusLeveledBase>
{
public:
  PapyrusLeveledBase(const std::string& name);
  const char* GetName() override { return strName.c_str(); }

  VarValue GetNumForms(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetNthForm(VarValue self, const std::vector<VarValue>& arguments);
  // LeveledItem.AddForm(form, level, count); LeveledActor and LeveledSpell
  // take no count.
  VarValue AddForm(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Revert(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

private:
  WorldState* GetWorldState() const;
  // Every entry's global form id: the record's own, then what scripts added.
  std::vector<uint32_t> GetFormIds(const espm::LookupResult& list) const;

  std::string strName;
};
