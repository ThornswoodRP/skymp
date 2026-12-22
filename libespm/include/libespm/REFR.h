#pragma once
#include "RecordHeader.h"
#include <optional>
#include <utility>
#include <vector>

#pragma pack(push, 1)

namespace espm {

class REFR : public RecordHeader
{
public:
  static constexpr auto kType = "REFR";

  struct LocationalData
  {
    float pos[3];
    float rotRadians[3];
  };

  struct DoorTeleport
  {
    uint32_t destinationDoor = 0;
    float pos[3];
    float rotRadians[3];
  };

  struct ActivationParentInfo
  {
    uint32_t refrId = 0;
    float delay = 0.f;
  };

  enum class MapMarkerFlags : uint8_t
  {
    None = 0,
    Visible = 1 << 0,
    CanTravelTo = 1 << 1,
    ShowAllHidden = 1 << 2
  };

  enum class MapMarkerType : uint16_t
  {
    None = 0,
    City = 1,
    Town = 2,
    Settlement = 3,
    Cave = 4,
    Camp = 5,
    Fort = 6,
    NordicRuins = 7,
    DwemerRuin = 8,
    Shipwreck = 9,
    Grove = 10,
    Landmark = 11,
    DragonLair = 12,
    Farm = 13,
    WoodMill = 14,
    Mine = 15,
    ImperialCamp = 16,
    StormcloakCamp = 17,
    Doomstone = 18,
    WheatMill = 19,
    Smelter = 20,
    Stable = 21,
    ImperialTower = 22,
    Clearing = 23,
    Pass = 24,
    Altar = 25,
    Rock = 26,
    Lighthouse = 27,
    OrcStronghold = 28,
    GiantCamp = 29,
    Shack = 30,
    NordicTower = 31,
    NordicDwelling = 32,
    Docks = 33,
    Shrine = 34,
    RiftenCastle = 35,
    RiftenCapitol = 36,
    WindhelmCastle = 37,
    WindhelmCapitol = 38,
    WhiterunCastle = 39,
    WhiterunCapitol = 40,
    SolitudeCastle = 41,
    SolitudeCapitol = 42,
    MarkarthCastle = 43,
    MarkarthCapitol = 44,
    WinterholdCastle = 45,
    WinterholdCapitol = 46,
    MorthalCastle = 47,
    MorthalCapitol = 48,
    FalkreathCastle = 49,
    FalkreathCapitol = 50,
    DawnstarCastle = 51,
    DawnstarCapitol = 52,
    Dlc02TempleOfMiraak = 53,
    Dlc02RavenRock = 54,
    Dlc02StandingStones = 55,
    Dlc02TelvanniTower = 56,
    Dlc02ToSkyrim = 57,
    Dlc02ToSolstheim = 58,
    Dlc02CastleKarstaag = 59
  };
  static_assert(sizeof(MapMarkerType) == 2);

  struct Data
  {
    uint32_t baseId = 0;
    float scale = 1;
    const LocationalData* loc = nullptr;
    const DoorTeleport* teleport = nullptr;
    const float* boundsDiv2 = nullptr;
    // THORNSWOOD (Thornswood #9076). XPRM's shape, 1 (box) when absent.
    uint32_t primitiveType = 1;
    // THORNSWOOD (Thornswood #9077). XTRI, the collision layer (COLL BNAM)
    // of the reference's primitive, when the record names one.
    std::optional<uint32_t> collisionLayer;
    uint32_t count = 0;
    uint8_t isParentActivationOnly = 0;
    std::vector<ActivationParentInfo> activationParents;
    // THORNSWOOD (Thornswood #8917). XESP: the reference this one is switched
    // on and off with, or 0. Opposite: on when that one is off.
    uint32_t enableParentId = 0;
    bool enableParentOpposite = false;
    // THORNSWOOD (Thornswood #8493). XEZN, the reference's own encounter
    // zone, or 0: its cell's.
    uint32_t encounterZoneId = 0;
    uint32_t linkedRefKeywordId = 0;
    uint32_t linkedRefId = 0;
    uint32_t ownerFaction = 0;
    // THORNSWOOD (Thornswood #8376). XLCN, a persistent reference's own
    // location, or 0: its editor location when it has one.
    uint32_t persistentLocationId = 0;

    // THORNSWOOD (Thornswood #8375). Every XLKR (keyword, reference) in
    // record order: a reference can be linked under several keywords, and
    // linkedRefKeywordId/linkedRefId above keep only the last.
    std::vector<std::pair<uint32_t, uint32_t>> linkedRefs;

    // XLRT: the location reference types (LCRT) the reference has.
    std::vector<uint32_t> locationRefTypeIds;

    // FULL: in-game name of the map marker.
    lstring mapMarkerName = 0;

    // FNAM: map marker flags; visible, can travel to, or show all hidden.
    MapMarkerFlags mapMarkerFlags = MapMarkerFlags::None;

    // TNAM: icon type for the map marker.
    MapMarkerType mapMarkerType = MapMarkerType::None;

    // THORNSWOOD (Thornswood #9062). XLOC, the lock the plugin puts on the
    // reference: present on every locked door and chest, and a reference
    // with it starts locked. Measured over Skyrim.esm on 14 Dec 2026: 1,277
    // references carry one, every one 20 bytes (level, three unused bytes,
    // the key, flags), and none has a flag saying locked, so having the
    // record is what makes it locked. The level is the game's: 1 Novice,
    // 25 Apprentice, 50 Adept, 75 Expert, 100 Master, 255 Requires Key
    // (278 locks say 0, which the game treats as the easiest). The key is a
    // KEYM's form id as this plugin numbers it, or 0.
    bool hasLock = false;
    uint8_t lockLevel = 0;
    uint32_t lockKeyId = 0;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(REFR) == sizeof(RecordHeader));

}

#pragma pack(pop)
