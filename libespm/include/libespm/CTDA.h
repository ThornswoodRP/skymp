#pragma once
#include <cstdint>
#include <string>

namespace espm {

// Not a record type, but a field type commonly used across different record
// types
struct CTDA
{
  enum class Operator : uint8_t
  {
    EqualTo = 0,
    NotEqualTo = 1,
    GreaterThen = 2,
    GreaterThenOrEqualTo = 3,
    LessThen = 4,
    LessThenOrEqualTo = 5
  };

  // THORNSWOOD (Thornswood #8582, #7247). The condition functions (the
  // function index) the server answers, said once for every file that tests
  // conditions: the server compiles its sources eight to a file (the unity
  // build), so two files each keeping their own list of these, with names in
  // common, could not share a batch. A file takes them with
  // `using enum espm::CTDA::Function;`.
  enum Function : uint16_t
  {
    kGetDistance = 1,
    kGetLocked = 5,
    kGetActorValue = 14,
    // Thornswood #10588: this one and the others it names, read there too.
    kGetLineOfSight = 27,
    kGetDisease = 39,
    kGetDisabled = 35,
    kGetDead = 46,
    kGetItemCount = 47,
    kGetQuestRunning = 56,
    kGetStage = 58,
    kGetStageDone = 59,
    kGetLockLevel = 65,
    kGetShouldAttack = 66,
    kGetInCell = 67,
    kGetIsRace = 69,
    kGetInFaction = 71,
    kGetIsID = 72,
    kGetGlobalValue = 74,
    kGetRandomPercent = 77, // Thornswood #10588
    kGetLevel = 80,
    kGetDeadCount = 84,
    kGetIsReference = 136,
    kHasSameEditorLocAsRef = 180,
    kHasSameEditorLocAsRefAlias = 181,
    // Thornswood #9889: read out of the game's own command table.
    kHasMagicEffect = 214, // Thornswood #10588
    kGetIsGhost = 237,     // Thornswood #10588
    kGetRestrained = 244,
    kIsInCombat = 289,     // Thornswood #10588
    kGetCombatState = 323, // Thornswood #10588
    kIsActor = 353,
    kIsEssential = 354,
    kGetInCurrentLoc = 359,
    kIsChild = 365,
    kHasPerk = 448,
    kGetPlayerTeammate = 453,
    kGetVATSFrontAreaFree = 518, // Thornswood #10588
    kGetLockIsBroken = 519,
    kGetQuestCompleted = 543,
    kHasKeyword = 560,
    kHasRefType = 561,
    kLocationHasKeyword = 562,
    kLocationHasRefType = 563,
    kGetIsEditorLocation = 565,
    kGetIsAliasRef = 566,
    kGetIsEditorLocAlias = 567,
    kIsSprinting = 568,
    kIsBlocking = 569,
    kGetCurrentCastingType = 571,  // Thornswood #10588
    kGetCurrentDeliveryType = 572, // Thornswood #10588
    kGetIsFlying = 594,            // Thornswood #10588
    kGetEquippedItemType = 597,
    kLocAliasIsLocation = 605,
    kLocAliasHasKeyword = 610,
    kGetVMQuestVariable = 629,
    kGetActorValuePercent = 640,
    kIsLinkedTo = 650,
    kWornHasKeyword = 682,
    kEPMagicSpellHasKeyword = 693,
    kEPMagicSpellHasSkill = 696,
    kIsAttackType = 697,
    kHasMagicEffectKeyword = 699,
    kIsCommandedActor = 700,
    kIsUndead = 715,
    kIsHostileToActor = 719
  };

  // Whether a value stands to the comparison value the way the operator asks.
  static bool Compare(float a, Operator op, float b) noexcept
  {
    switch (op) {
      case Operator::EqualTo:
        return a == b;
      case Operator::NotEqualTo:
        return a != b;
      case Operator::GreaterThen:
        return a > b;
      case Operator::GreaterThenOrEqualTo:
        return a >= b;
      case Operator::LessThen:
        return a < b;
      case Operator::LessThenOrEqualTo:
        return a <= b;
    }
    return false;
  }

  enum class Flags : uint8_t
  {
    ANDORDEFAULT = 0x00,
    OR = 0x01,
    Parameters = 0x02,
    UseGlobal = 0x04,
    UsePackData = 0x08,
    SwapSubject = 0x10
  };

  enum class RunOnTypeFlags : uint32_t
  {
    Subject = 0,
    Target = 1,
    Reference = 2,
    CombatTarget = 3,
    LinkedReference = 4,
    QuestAlias = 5,
    PackageData = 6,
    EventData = 7
  };

  struct DefaultData
  {
    uint32_t firstParameter = 0;
    uint32_t secondParameter = 0;
  };
  static_assert(sizeof(DefaultData) == 8);

  struct EventData
  {
    uint16_t eventFunction = 0;
    char eventMember[2];
    uint32_t parameter = 0;
  };
  static_assert(sizeof(EventData) == 8);

  uint8_t operatorFlag = 0;
  uint8_t unknown[3];
  float comparisonValue = 0;
  uint16_t functionIndex = 0;
  uint8_t padding[2];

  // Default/Event data
  uint8_t functionData[8];

  RunOnTypeFlags runOnType;
  int32_t reference = 0;
  int32_t unknown2 = 0;

  Operator GetOperator() const
  {
    uint8_t firstBit = static_cast<uint8_t>((operatorFlag & 0x80) ? 4 : 0);
    uint8_t secondBit = static_cast<uint8_t>((operatorFlag & 0x40) ? 2 : 0);
    uint8_t thirdBit = static_cast<uint8_t>((operatorFlag & 0x20) ? 1 : 0);

    return static_cast<Operator>(firstBit + secondBit + thirdBit);
  }

  Flags GetFlags() const
  {
    uint8_t firstBit = static_cast<uint8_t>((operatorFlag & 0x10) ? 16 : 0);
    uint8_t secondBit = static_cast<uint8_t>((operatorFlag & 0x08) ? 8 : 0);
    uint8_t thirdBit = static_cast<uint8_t>((operatorFlag & 0x04) ? 4 : 0);
    uint8_t fourthBit = static_cast<uint8_t>((operatorFlag & 0x02) ? 2 : 0);
    uint8_t fifthBit = static_cast<uint8_t>((operatorFlag & 0x01) ? 1 : 0);

    return static_cast<Flags>(firstBit + secondBit + thirdBit + fourthBit +
                              fifthBit);
  }

  DefaultData GetDefaultData() const
  {
    return *reinterpret_cast<const DefaultData*>(functionData);
  }

  EventData GetEventData() const
  {
    return *reinterpret_cast<const EventData*>(functionData);
  }
};
static_assert(sizeof(CTDA) == 32);

// A condition as a record holds it: the CTDA and, for the functions that
// take one, the string parameters CIS1 and CIS2 that follow it (Thornswood
// #4507 for an idle's, Thornswood #8376 for a quest log entry's:
// GetVMQuestVariable names its variable in CIS2). The CTDA's own parameter
// holds no meaning then.
struct ConditionRecord
{
  CTDA ctda;
  std::string firstStringParameter;
  std::string secondStringParameter;
};

}
