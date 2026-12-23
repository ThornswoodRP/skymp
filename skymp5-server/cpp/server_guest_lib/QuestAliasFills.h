#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

class WorldState;
class QuestGameObject;
class MpActor;

// THORNSWOOD (Thornswood #8375). What the server reads to fill a quest alias
// the way the game fills it: a location's references of a location ref type,
// a reference's location, its linked references, its persistent references,
// and a location's keywords and parents. Everything is read from the
// plugins, once, the first time an alias needs it. Quest conditions (an
// alias's Match Conditions and a stage's log entries, QuestConditions) read
// the same (Thornswood #8376).
//
// A reference's editor location is the location the game gives it in the
// editor, measured on Skyrim.esm: its persistent location (REFR XLCN) when it
// has one; else its cell's location (CELL XLCN); else, for a persistent
// reference in a worldspace's persistent cell, the location of the exterior
// cell at its position (the Riverwood RadiantReservedMarker 0x2ceaa has
// neither and is Riverwood's by the cell at 5,-11).
class QuestAliasWorld
{
public:
  explicit QuestAliasWorld(WorldState& worldState);

  uint32_t EditorLocationOf(uint32_t refId);

  // Where the reference is now: the location of the cell it is in, or of
  // the exterior cell at its position (loads the reference). Its editor
  // location when it is not a form the server has.
  uint32_t CurrentLocationOf(uint32_t refId);

  // The cell the reference is in now (loads the reference): its interior
  // cell, or the exterior cell at its position. The cell its plugin places
  // it in when it is not a form the server has. 0 when none.
  uint32_t CurrentCellOf(uint32_t refId);

  // Whether location is ancestor or one of its child locations.
  bool IsOrIsIn(uint32_t location, uint32_t ancestor);

  uint32_t ParentLocationOf(uint32_t locationId);
  bool LocationHasKeyword(uint32_t locationId, uint32_t keywordId);

  // locationId or the first of its parents with keywordId, any location when
  // keywordId is 0; 0 when none has it.
  uint32_t LocationOrParentWithKeyword(uint32_t locationId,
                                       uint32_t keywordId);

  // Whether the location's own list (LCSR/ACSR) names a reference of the
  // type.
  bool LocationHasRefType(uint32_t locationId, uint32_t refTypeId);

  // A location's references of a location ref type: those its own list
  // names, then those whose XLRT has the type and whose editor location is
  // the location, in form id order; each once.
  std::vector<uint32_t> RefsOfTypeIn(uint32_t locationId, uint32_t refTypeId);

  // Whether the reference has the type, by its XLRT or a location's list.
  bool RefHasRefType(uint32_t refId, uint32_t refTypeId);

  // The references linked to this one (their XLKR names it), any keyword.
  const std::vector<uint32_t>& LinkedRefChildren(uint32_t refId);

  // Whether the reference's XLKR links it to target under keyword (any
  // keyword when keywordId is 0).
  bool IsLinkedTo(uint32_t refId, uint32_t targetId, uint32_t keywordId);

  // Every persistent placed reference in the plugins, in form id order.
  const std::vector<uint32_t>& PersistentRefs();

  // Every location in the plugins, in form id order.
  const std::vector<uint32_t>& Locations();

  // The base of a reference: the loaded form's, else the record's; 0 when
  // the id is not a reference.
  uint32_t BaseOf(uint32_t refId);

  // The cell a placed reference is in, by its record (an exterior
  // reference's own cell, not its worldspace); 0 when none.
  uint32_t CellOf(uint32_t refId);

  // The base's keywords (KWDA), by global id.
  std::vector<uint32_t> BaseKeywordsOf(uint32_t refId);

private:
  struct LocationData
  {
    uint32_t parent = 0;
    std::vector<uint32_t> keywords;
    std::vector<std::pair<uint32_t, uint32_t>> typedRefs; // (type, ref)
  };

  const LocationData& Location(uint32_t locationId);
  void IndexRefs();
  void IndexCells();
  // The exterior cell at a position in a worldspace, 0 when the plugins
  // have none there.
  uint32_t ExteriorCellAt(uint32_t worldId, float x, float y);
  uint32_t LocationOfCell(uint32_t cellId);

  WorldState& worldState;
  std::unordered_map<uint32_t, LocationData> locations;
  std::optional<std::vector<uint32_t>> locationIds;
  bool refsIndexed = false;
  std::unordered_map<uint32_t, std::vector<uint32_t>> refsOfType;
  std::unordered_map<uint32_t, std::vector<uint32_t>> refTypesOfRef;
  std::unordered_map<uint32_t, std::vector<uint32_t>> linkChildren;
  std::vector<uint32_t> persistentRefs;
  bool cellsIndexed = false;
  // (worldspace, x, y) of an exterior cell to the cell.
  std::map<std::tuple<uint32_t, int32_t, int32_t>, uint32_t> exteriorCells;
  std::vector<uint32_t> noRefs;
};
