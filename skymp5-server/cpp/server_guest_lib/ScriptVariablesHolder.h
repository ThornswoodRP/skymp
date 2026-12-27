#pragma once
#include "SavedScripts.h"
#include "libespm/Loader.h"
#include "papyrus-vm/CIString.h"
#include "papyrus-vm/VirtualMachine.h"
#include <functional>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

class EspmGameObject;
class WorldState;

class ScriptVariablesHolder : public IVariablesHolder
{
public:
  ScriptVariablesHolder(const std::string& myScriptName,
                        espm::LookupResult baseRecordWithScripts,
                        espm::LookupResult refrRecordWithScripts,
                        const espm::CombineBrowser* browser,
                        espm::CompressedFieldsCache* compressedFieldsCache,
                        WorldState* worldState);

  // THORNSWOOD (Thornswood #8191). For a script whose properties are not in
  // a record's own script list: a quest alias's script, which the quest's
  // VMAD holds after the quest's own scripts. owner is the record that holds
  // it, whose plugin its form ids are relative to.
  ScriptVariablesHolder(const espm::Script& script, espm::LookupResult owner,
                        const espm::CombineBrowser* browser,
                        espm::CompressedFieldsCache* compressedFieldsCache,
                        WorldState* worldState);

  VarValue* GetVariableByName(const char* name, const PexScript& pex) override;

  // THORNSWOOD (Thornswood #8402). The script's saved state from before a
  // restart (SavedScripts.h), given before the script runs: its variables
  // and its state take the saved values when they are first read, in place
  // of the script's and its record's.
  void SetSaved(const SavedScript& saved);

  // The script's state to save: its state and every variable it holds, or
  // what it was given by SetSaved while it has not run since, or nullopt
  // when it never ran.
  std::optional<SavedScript> GetSaved() const;

  // The script's name, as its object's record names it.
  const std::string& GetScriptName() const noexcept { return myScriptName; }

private:
  // THORNSWOOD (Thornswood #10228). The variables one script declares. A
  // script that extends another holds the other's as well, each in its own
  // table: the script reads and writes the ones it inherits, and two scripts
  // may each have a variable of the same name.
  struct Table
  {
    CIString script;
    CIMap<VarValue> vars;
  };

  void FillTables(const PexScript& asking);
  void ApplySavedVariables();
  void FillProperties();
  static Table MakeTable(const PexScript& pex);
  // The variable in the first table from this one on, towards the scripts it
  // extends, that has it, or null.
  VarValue* Find(const CIString& name, size_t from = 0);
  bool IsShadowed(const CIString& name, size_t table) const;
  void FillState(const PexScript& pex);

  struct Script
  {
    espm::Script script;

    // To decode formIds for property values of Object type
    std::function<uint32_t(uint32_t rawId)> toGlobalId;
  };

  std::optional<Script> GetScript(const espm::LookupResult& lookupRes);

  struct ScriptsCache
  {
    // By form id, and the alias id above it for a quest alias (#8191).
    std::unordered_map<uint64_t, std::shared_ptr<IGameObject>> objectsHolder;
  };

  VarValue CastPrimitivePropertyValue(
    const espm::CombineBrowser& br, ScriptsCache& st,
    const espm::Property::Value& propValue, espm::Property::Type type,
    const std::function<uint32_t(uint32_t)>& toGlobalId,
    WorldState* worldState);

  void CastProperty(const espm::CombineBrowser& br, const espm::Property& prop,
                    VarValue* out, ScriptsCache* scriptsCache,
                    const std::function<uint32_t(uint32_t)>& toGlobalId,
                    WorldState* worldState);

  static espm::Property::Type GetElementType(espm::Property::Type arrayType);

  espm::LookupResult baseRecordWithScripts;
  espm::LookupResult refrRecordWithScripts;
  std::optional<Script> givenScript;
  std::string myScriptName;
  const espm::CombineBrowser* const browser;
  // This script's, then the one's it extends, and so on. Empty until a
  // variable is first asked for.
  std::vector<Table> tables;
  // THORNSWOOD (Thornswood #10229). Which variables start as the player,
  // so that a script clearing one can be told from an old failed lookup.
  std::set<const VarValue*> playerDefaults;
  VarValue state;
  std::unique_ptr<ScriptsCache> scriptsCache;
  espm::CompressedFieldsCache* const compressedFieldsCache;
  WorldState* const worldState;
  // Thornswood #8402.
  std::optional<SavedScript> saved;
  // The objects saved variables name that nothing else owns (a record's).
  std::vector<std::shared_ptr<IGameObject>> restoredObjects;
  // Variables already said to be not kept, so it is said once.
  mutable std::set<std::string> toldNotKept;
};

// THORNSWOOD (Thornswood #8402). The saved state of a script object's
// scripts: each script's that ran (ScriptVariablesHolder::GetSaved), and a
// script that is in earlier but is not attached now (its script is missing
// from the script storage) kept as it was, so nothing saved is lost while it
// is away. updateDue is the object's single update.
SavedScripts GetSavedScripts(
  const std::vector<std::shared_ptr<ActivePexInstance>>& instances,
  const std::optional<SavedScripts>& earlier, int64_t updateDue);

// Gives each script its saved state, before any of them runs.
void SetSavedScripts(
  const std::vector<std::shared_ptr<ActivePexInstance>>& instances,
  const SavedScripts& saved);
