#pragma once
#include "CTDA.h"
#include "RecordHeader.h"
#include "ScriptData.h"

#pragma pack(push, 1)

namespace espm {

class QUST final : public RecordHeader
{
public:
  static constexpr auto kType = "QUST";

  struct QuestData
  {
    enum MainFlags : uint8_t
    {
      StartGameEnabled = 0x01,
      UnusedM = 0x02,
      WildernessEncounter = 0x04,
      AllowRepeatedStages = 0x08,
      UnknownM = 0x10
    };

    enum PrimaryFlags : uint8_t
    {
      RunOnce = 0x01,
      ExcludeFromDialogueExport = 0x02,
      WarnOnAliasFillFailure = 0x04,
      UnusedP = 0x08,
      UnknownP = 0x10
    };

    enum QuestType : uint32_t
    {
      None,
      MainQuest,
      MagesGuild,
      ThievesGuild,
      DarkBrotherhood,
      ComponionQuests,
      Miscellaneous,
      DaedricQuests,
      SideQuests,
      CivilWar,
      DLC01Vampire,
      DLC02Dragonborn
    };

    MainFlags mainFlags = UnknownM;
    PrimaryFlags primaryFlags = UnknownP;
    uint8_t priority = 0;
    uint8_t unknown = 0;
    uint32_t unknown2 = 0;
    QuestType questType = QuestType::None;
  };
  static_assert(sizeof(QuestData) == 12);

  struct QuestStage
  {
    struct JournalIndex
    {
      enum IndexFlags : uint8_t
      {
        StartUpStage = 0x02,
        ShutDownStage = 0x04,
        KeepInstanceDataFromHereOn = 0x08
      };

      int16_t index;
      IndexFlags flags;
      uint8_t unknown;
    };

    struct QuestLogEntry
    {
      enum LogFlags : unsigned char
      {
        CompleteQuest = 0x01,
        FailQuest = 0x02
      };

      LogFlags logFlags;
      // THORNSWOOD (Thornswood #8376). The entry's conditions. Setting the
      // stage runs the fragment of every log entry whose conditions hold,
      // in the record's order; an entry with none always holds.
      std::vector<ConditionRecord> conditions;
      const char* journalEntry = nullptr;
      // skip SCHR
    };

    // Multiple sections can appear in a single record, and 1 or more log
    // entries can appear within each INDX field.
    const JournalIndex* journalIndex;
    std::vector<QuestLogEntry> logEntries;
  };

  struct QuestObjective
  {
    struct QuestTarget
    {
      int32_t targetAlias;
      int32_t flags;
      // skip vector<CTDA>
    };

    int16_t index;
    int32_t flags;
    const char* nodeName;
    std::vector<QuestTarget> questTargets;
  };

  struct Alias
  {
    struct Container
    {
      uint32_t ItemID;
      uint32_t ItemCount;
    };
    static_assert(sizeof(Container) == 8);

    enum AliasFlags : uint32_t
    {
      ReservesLocationOrReference = 0x01,
      Optional = 0x02,
      QuestObject = 0x04,
      AllowReuseInQuest = 0x08,
      AllowDead = 0x10,
      InLoadedArea = 0x20,
      Essential = 0x40,
      AllowDisabled = 0x80,
      StoresText = 0x100,
      AllowReserved = 0x200,
      Protected = 0x400,
      // THORNSWOOD (Thornswood #8375). Bit 11 is "Forced By Aliases" (an
      // alias filled only by another alias's ALFI), not a missing fill type.
      ForcedByAliases = 0x800,
      AllowDestroyed = 0x1000,
      Closest = 0x2000,
      UsesStoredText = 0x4000,
      InitiallyDisabled = 0x8000,
      AllowCleared = 0x10000,
      ClearsNameWhenRemoved = 0x20000
    };

    enum Level : uint32_t
    {
      Easy,
      Medium,
      Hard,
      VeryHard,
      None
    };

    uint32_t aliasID;
    uint32_t locationID;
    // THORNSWOOD (Thornswood #8191). Set for an alias that ALLS starts: its
    // id is locationID, and it holds a location, not a reference.
    bool isLocationAlias = false;
    const char* aliasName;
    AliasFlags flags;
    uint32_t forcedIntoAlias;
    uint32_t aliasCreatedObject;
    uint32_t createAt;
    Level createLevel;
    // THORNSWOOD (Thornswood #8375). An alias id can be 0, so each field
    // that names one says whether the record has it. ALCA is the alias the
    // object is created at (or in, when createIn) and a create flag.
    bool hasForcedIntoAlias = false;
    bool hasCreateAt = false;
    int16_t createAtAlias = -1;
    bool createIn = false;
    bool hasExternalAlias = false;
    bool hasReferenceAliasLocation = false;
    bool hasNearAlias = false;
    // The alias's own conditions (Match Conditions), in record order, with
    // their string parameters (Thornswood #8376: one condition type for a
    // quest's aliases and its log entries).
    std::vector<ConditionRecord> conditions;
    uint32_t externalAliasReference;
    uint32_t externalAlias;
    uint32_t referenceAliasLocation;
    uint32_t keyword;
    uint32_t locationAliasReference;
    uint32_t aliasReferenceType;
    const char* fromEvent;
    const char* eventData;
    uint32_t aliasForcedLocation;
    uint32_t aliasForcedReference;
    uint32_t nearAlias;
    uint32_t nearType;
    uint32_t aliasUniqueActor;
    uint32_t keywordsCount;
    std::vector<uint32_t> keywords;
    uint32_t containersCount;
    std::vector<Container> containers;
    uint32_t spectatorOverride;
    uint32_t observeDeadBodyOverride;
    uint32_t guardWarnOverride;
    uint32_t combatOverride;
    uint32_t displayName;
    std::vector<uint32_t> aliasSpells;
    std::vector<uint32_t> aliasFactions;
    std::vector<uint32_t> aliasPackageData;
    uint32_t voiceType;
    // ALED (EOF Marker) - empty - Marks the end of any given alias entry.
  };

  struct Data
  {
    const char* editorId = "";
    ScriptData scriptData;
    const char* questName = "";
    const QuestData* questData = nullptr;
    const char* eventName = "";
    uint32_t displayGlobals = 0;
    const char* objectWindowFilter = "";
    // skip vector<CTDA>
    std::vector<QuestStage> questStages;
    std::vector<QuestObjective> questObjectives;
    int32_t nextAliasId = 0;
    std::vector<Alias> aliases;
  };

  // THORNSWOOD (Thornswood #8191). What a quest's VMAD holds after its own
  // scripts: the stage fragments (the function of the quest's fragment
  // script a stage runs when it is set) and each alias's own scripts.
  struct StageFragment
  {
    uint16_t stage = 0;
    int32_t logIndex = 0;
    std::string scriptName;
    std::string fragmentName;
  };

  struct AliasScripts
  {
    int16_t aliasId = -1;
    ScriptData scriptData;
  };

  struct Fragments
  {
    std::vector<StageFragment> stages;
    std::vector<AliasScripts> aliases;
  };

  Fragments GetFragments(
    CompressedFieldsCache& compressedFieldsCache) const noexcept;

  std::vector<Alias> GetQuestAliases(
    CompressedFieldsCache& compressedFieldsCache) const noexcept;

  std::vector<QuestObjective> GetQuestObjectives(
    CompressedFieldsCache& compressedFieldsCache) const noexcept;

  std::vector<QuestStage> GetQuestStages(
    CompressedFieldsCache& compressedFieldsCache) const noexcept;

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(QUST) == sizeof(RecordHeader));

}

#pragma pack(pop)
