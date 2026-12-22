#include "EnableParents.h"
#include <algorithm>

bool EnableParents::Note(uint32_t parentId, const Child& child,
                         uint32_t cellOrWorld)
{
  auto& parent = parents[parentId];
  if (parentByChild.emplace(child.formId, ParentOf{ parentId, child.opposite })
        .second) {
    parent.children.push_back(child);
  } else if (child.serverMakes) {
    // Known before only as the parent of another one.
    for (auto& known : parent.children) {
      known.serverMakes = known.serverMakes || known.formId == child.formId;
    }
  }
  return parent.places.insert(cellOrWorld).second;
}

std::optional<EnableParents::ParentOf> EnableParents::FindParent(
  uint32_t childId) const
{
  const auto it = parentByChild.find(childId);
  return it == parentByChild.end() ? std::nullopt
                                   : std::optional<ParentOf>(it->second);
}

std::vector<EnableParents::Child> EnableParents::GetChildren(
  uint32_t parentId) const
{
  const auto it = parents.find(parentId);
  return it == parents.end() ? std::vector<Child>{} : it->second.children;
}

std::set<uint32_t> EnableParents::GetPlaces(uint32_t parentId) const
{
  const auto it = parents.find(parentId);
  return it == parents.end() ? std::set<uint32_t>{} : it->second.places;
}

void EnableParents::NoteSwitched(uint32_t parentId, uint32_t cellOrWorld)
{
  switched[parentId] = cellOrWorld;
}

bool EnableParents::WasSwitched(uint32_t parentId) const
{
  return switched.count(parentId) > 0;
}

std::vector<uint32_t> EnableParents::GetSwitched(uint32_t cellOrWorld) const
{
  std::vector<uint32_t> res;
  for (const auto& [parentId, ownPlace] : switched) {
    const auto it = parents.find(parentId);
    if (it != parents.end() &&
        (ownPlace == cellOrWorld || it->second.places.count(cellOrWorld))) {
      res.push_back(parentId);
    }
  }
  std::sort(res.begin(), res.end());
  return res;
}
