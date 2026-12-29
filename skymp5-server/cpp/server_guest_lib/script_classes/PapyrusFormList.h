#pragma once
#include "IPapyrusClass.h"

class WorldState;

class PapyrusFormList final : public IPapyrusClass<PapyrusFormList>
{
public:
  const char* GetName() override { return "FormList"; }

  VarValue GetSize(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetAt(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Find(VarValue self, const std::vector<VarValue>& arguments) const;
  // THORNSWOOD (Thornswood #8582). Whether the form is in the list: an oil
  // pool asks it of what hit it (TrapExplosiveGas).
  VarValue HasForm(VarValue self,
                   const std::vector<VarValue>& arguments) const;
  // THORNSWOOD (Thornswood #10115). What scripts add sits beside the record
  // in WorldState::scriptAddedForms, as in the game.
  VarValue AddForm(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RemoveAddedForm(VarValue self,
                           const std::vector<VarValue>& arguments);
  VarValue Revert(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

  // Every form in the list as global form ids, as GetAt orders them: what
  // scripts added (newest first), then the record's own. worldState may be
  // null, which leaves out what scripts added.
  static std::vector<uint32_t> GetForms(const espm::LookupResult& formList,
                                        WorldState* worldState);

private:
  WorldState* GetWorldState() const;
  // Thornswood #10588. What the scripts of the magic effect that is calling
  // put in this list for the actor it is on (MagicEffectScripts::ListOf), or
  // nullptr when no effect's script calls.
  std::vector<uint32_t>* OwnFormsOf(const VarValue& self) const;
  // GetForms, with the calling effect's own first.
  std::vector<uint32_t> FormsFor(const VarValue& self) const;
};
