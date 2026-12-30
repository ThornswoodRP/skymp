#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

// What game scripts add to leveled lists and form lists while the server
// runs: LeveledItem, LeveledActor and LeveledSpell AddForm, and FormList
// AddForm. As in the game, the additions sit beside the record and not in
// it, and Revert takes them off again. Mods fill their leveled lists this way
// when the server starts, so without it nothing they add ever drops, sells
// or spawns (Thornswood #10115).
class ScriptAddedForms
{
public:
  struct LeveledEntry
  {
    uint32_t formId = 0; // global
    uint32_t level = 0;
    uint32_t count = 1;
  };

  void AddToLeveledList(uint32_t listId, const LeveledEntry& entry);
  // nullptr when scripts added nothing to the list
  const std::vector<LeveledEntry>* GetLeveledList(uint32_t listId) const;
  void RevertLeveledList(uint32_t listId);

  // False when the list already holds the form, which the game does not add
  // twice.
  bool AddToFormList(uint32_t listId, uint32_t formId);
  // False when a script never added the form: the record's own forms stay.
  bool RemoveFromFormList(uint32_t listId, uint32_t formId);
  // The added forms, newest first, as the game puts them before the
  // record's own; nullptr when scripts added nothing to the list.
  const std::vector<uint32_t>* GetFormList(uint32_t listId) const;
  void RevertFormList(uint32_t listId);
  void ForgetReference(uint32_t formId);

  void Clear();

private:
  void UnlinkReference(uint32_t listId, uint32_t formId);
  std::unordered_map<uint32_t, std::vector<LeveledEntry>> leveledLists;
  std::unordered_map<uint32_t, std::vector<uint32_t>> formLists;
  // Only FF references can disappear. Visit only their own lists on removal.
  std::unordered_map<uint32_t, std::vector<uint32_t>> listsByReference;
};
