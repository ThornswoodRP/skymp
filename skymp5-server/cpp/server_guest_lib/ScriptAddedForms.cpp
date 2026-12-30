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
  if (formId >= 0xff000000) {
    listsByReference[formId].push_back(listId);
  }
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
  UnlinkReference(listId, formId);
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
  if (auto list = formLists.extract(listId)) {
    if (listsByReference.empty()) {
      return;
    }
    for (auto formId : list.mapped()) {
      UnlinkReference(listId, formId);
    }
  }
}

void ScriptAddedForms::UnlinkReference(uint32_t listId, uint32_t formId)
{
  if (formId < 0xff000000) {
    return;
  }
  auto it = listsByReference.find(formId);
  if (it != listsByReference.end()) {
    std::erase(it->second, listId);
    if (it->second.empty()) {
      listsByReference.erase(it);
    }
  }
}

void ScriptAddedForms::ForgetReference(uint32_t formId)
{
  if (listsByReference.empty()) {
    return;
  }
  if (auto lists = listsByReference.extract(formId)) {
    for (auto listId : lists.mapped()) {
      RemoveFromFormList(listId, formId);
    }
  }
}

void ScriptAddedForms::Clear()
{
  leveledLists.clear();
  formLists.clear();
  listsByReference.clear();
}
