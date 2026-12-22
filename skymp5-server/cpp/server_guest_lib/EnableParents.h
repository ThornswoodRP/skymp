#pragma once
#include <cstdint>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

/*
  THORNSWOOD (Thornswood #8917). Which references follow an enable parent
  (XESP): the game switches them on and off with that one reference, or the
  other way round when the record says opposite. A dungeon places most of what
  a lever or a trigger shows or takes away like this, behind one marker.

  This only remembers what the records say, for the references that streamed
  in, and which parents were switched since the plugins placed them.
  WorldState does the switching (WorldState::OnReferenceSwitched).
*/
class EnableParents
{
public:
  struct Child
  {
    uint32_t formId = 0;
    // On when the parent is off, and off when it is on.
    bool opposite = false;
    // Of a kind the server makes for itself, so one it left out because its
    // plugin places it switched off is made when its parent shows it.
    bool serverMakes = false;
  };

  struct ParentOf
  {
    uint32_t formId = 0;
    bool opposite = false;
  };

  // Answers whether the parent had no reference in this cell or world before.
  // A parent can follow a parent of its own: it is noted as a child of that
  // one, in the place where what follows it stands (Thornswood #9964).
  bool Note(uint32_t parentId, const Child& child, uint32_t cellOrWorld);

  [[nodiscard]] std::optional<ParentOf> FindParent(uint32_t childId) const;
  [[nodiscard]] std::vector<Child> GetChildren(uint32_t parentId) const;
  // The cells and worlds the parent's children stand in.
  [[nodiscard]] std::set<uint32_t> GetPlaces(uint32_t parentId) const;

  // A parent that has been switched stays noted when it is switched back: a
  // person who saw it switched has to hear of that too.
  void NoteSwitched(uint32_t parentId, uint32_t cellOrWorld);
  [[nodiscard]] bool WasSwitched(uint32_t parentId) const;
  // The switched parents that stand, or have a child, in this place.
  [[nodiscard]] std::vector<uint32_t> GetSwitched(uint32_t cellOrWorld) const;

private:
  struct Parent
  {
    std::vector<Child> children;
    std::set<uint32_t> places;
  };

  std::unordered_map<uint32_t, Parent> parents;
  std::unordered_map<uint32_t, ParentOf> parentByChild;
  // Each with the place the parent itself stands in.
  std::unordered_map<uint32_t, uint32_t> switched;
};
