#include "ScriptAddedForms.h"

#include <algorithm>

void ScriptAddedForms::AddToLeveledList(uint32_t listId,
                                        const LeveledEntry& entry)
{
  leveledLists[listId].push_back(entry);
}

const std::vector<ScriptAddedForms::LeveledEntry>*
ScriptAddedForms::GetLeveledList(uint32_t listId) const
{
  auto it = leveledLists.find(listId);
  return it == leveledLists.end() ? nullptr : &it->second;
}

void ScriptAddedForms::RevertLeveledList(uint32_t listId)
{
  leveledLists.erase(listId);
}

bool ScriptAddedForms::AddToFormList(uint32_t listId, uint32_t formId)
{
  auto& added = formLists[listId];
  if (std::find(added.begin(), added.end(), formId) != added.end()) {
    return false;
  }
  added.insert(added.begin(), formId);
  return true;
}

bool ScriptAddedForms::RemoveFromFormList(uint32_t listId, uint32_t formId)
{
  auto it = formLists.find(listId);
  if (it == formLists.end()) {
    return false;
  }
  auto& added = it->second;
  auto at = std::find(added.begin(), added.end(), formId);
  if (at == added.end()) {
    return false;
  }
  added.erase(at);
  if (added.empty()) {
    formLists.erase(it);
  }
  return true;
}

const std::vector<uint32_t>* ScriptAddedForms::GetFormList(
  uint32_t listId) const
{
  auto it = formLists.find(listId);
  return it == formLists.end() ? nullptr : &it->second;
}

void ScriptAddedForms::RevertFormList(uint32_t listId)
{
  formLists.erase(listId);
}

void ScriptAddedForms::Clear()
{
  leveledLists.clear();
  formLists.clear();
}
