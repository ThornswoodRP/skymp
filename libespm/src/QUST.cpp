#include "libespm/QUST.h"
#include "libespm/RecordHeaderAccess.h"
#include "libespm/Utils.h"
#include <cstring>
#include <spdlog/spdlog.h>

namespace espm {

namespace {
std::string ReadZString(const char* data, uint32_t dataSize)
{
  return std::string(data, strnlen(data, dataSize));
}
}

std::vector<QUST::Alias> QUST::GetQuestAliases(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  std::vector<Alias> result;

  // THORNSWOOD (Thornswood #8375). An alias runs from its ALST or ALLS to
  // its ALED. Fields of the same name come before the first alias (the
  // quest's own conditions, its stages' and its objectives' CTDA), so a
  // field is the alias's only between the two.
  bool inAlias = false;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "ALST", 4)) {
        result.push_back(Alias());
        result.back().aliasID = *reinterpret_cast<const uint32_t*>(data);
        inAlias = true;
      } else if (!std::memcmp(type, "ALLS", 4)) {
        result.push_back(Alias());
        result.back().locationID = *reinterpret_cast<const uint32_t*>(data);
        result.back().isLocationAlias = true;
        inAlias = true;
      } else if (!inAlias) {
        return;
      } else if (!std::memcmp(type, "ALED", 4)) {
        inAlias = false;
      } else if (!std::memcmp(type, "CTDA", 4)) {
        if (dataSize >= sizeof(CTDA)) {
          ConditionRecord condition;
          std::memcpy(&condition.ctda, data, sizeof(CTDA));
          result.back().conditions.push_back(std::move(condition));
        }
      } else if (!std::memcmp(type, "CIS1", 4)) {
        if (!result.back().conditions.empty()) {
          result.back().conditions.back().firstStringParameter =
            ReadZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "CIS2", 4)) {
        if (!result.back().conditions.empty()) {
          result.back().conditions.back().secondStringParameter =
            ReadZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "ALID", 4)) {
        result.back().aliasName = data;
      } else if (!std::memcmp(type, "FNAM", 4)) {
        result.back().flags =
          *reinterpret_cast<const Alias::AliasFlags*>(data);
      } else if (!std::memcmp(type, "ALFI", 4)) {
        result.back().forcedIntoAlias =
          *reinterpret_cast<const uint32_t*>(data);
        result.back().hasForcedIntoAlias =
          *reinterpret_cast<const int32_t*>(data) >= 0;
      } else if (!std::memcmp(type, "ALCO", 4)) {
        result.back().aliasCreatedObject =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALCA", 4)) {
        // int16 alias, uint16 create: 0x0000 at the alias, 0x8000 in it.
        result.back().createAt = *reinterpret_cast<const uint32_t*>(data);
        result.back().hasCreateAt = true;
        result.back().createAtAlias = *reinterpret_cast<const int16_t*>(data);
        result.back().createIn =
          (*reinterpret_cast<const uint16_t*>(data + 2) & 0x8000) != 0;
      } else if (!std::memcmp(type, "ALCL", 4)) {
        result.back().createLevel =
          *reinterpret_cast<const Alias::Level*>(data);
      } else if (!std::memcmp(type, "ALEQ", 4)) {
        result.back().externalAliasReference =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALEA", 4)) {
        result.back().externalAlias = *reinterpret_cast<const uint32_t*>(data);
        result.back().hasExternalAlias = true;
      } else if (!std::memcmp(type, "ALFA", 4)) {
        // A reference alias's Location Alias Reference (with ALRT), or a
        // location alias's Reference Alias Location (with KNAM).
        result.back().referenceAliasLocation =
          *reinterpret_cast<const uint32_t*>(data);
        result.back().hasReferenceAliasLocation = true;
      } else if (!std::memcmp(type, "KNAM", 4)) {
        result.back().keyword = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALRT", 4)) {
        result.back().aliasReferenceType =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALFE", 4)) {
        result.back().fromEvent = data;
      } else if (!std::memcmp(type, "ALFD", 4)) {
        result.back().eventData = data;
      } else if (!std::memcmp(type, "ALFL", 4)) {
        result.back().aliasForcedLocation =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALFR", 4)) {
        result.back().aliasForcedReference =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALNA", 4)) {
        result.back().nearAlias = *reinterpret_cast<const uint32_t*>(data);
        result.back().hasNearAlias = true;
      } else if (!std::memcmp(type, "ALNT", 4)) {
        result.back().nearType = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALUA", 4)) {
        result.back().aliasUniqueActor =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "KSIZ", 4)) {
        result.back().keywordsCount = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "KWDA", 4)) {
        // The alias's own KWDA: GetKeywordIds reads the record's first.
        result.back().keywords.assign(reinterpret_cast<const uint32_t*>(data),
                                      reinterpret_cast<const uint32_t*>(data) +
                                        dataSize / 4);
      } else if (!std::memcmp(type, "COCT", 4)) {
        result.back().containersCount =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "CNTO", 4)) {
        result.back().containers.push_back(
          *reinterpret_cast<const Alias::Container*>(data));
      } else if (!std::memcmp(type, "SPOR", 4)) {
        result.back().spectatorOverride =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "OCOR", 4)) {
        result.back().observeDeadBodyOverride =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "GWOR", 4)) {
        result.back().guardWarnOverride =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ECOR", 4)) {
        result.back().combatOverride =
          *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALDN", 4)) {
        result.back().displayName = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ALSP", 4)) {
        result.back().aliasSpells.push_back(
          *reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "ALFC", 4)) {
        result.back().aliasFactions.push_back(
          *reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "ALPC", 4)) {
        result.back().aliasPackageData.push_back(
          *reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "VTCK", 4)) {
        result.back().voiceType = *reinterpret_cast<const uint32_t*>(data);
      }
    },
    compressedFieldsCache);
  return result;
}

std::vector<QUST::QuestObjective> QUST::GetQuestObjectives(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  std::vector<QuestObjective> result;

  // FNAM also can occur in Alias, so we need to skip it when last Objective
  // will be filled
  bool backFlagsEntered = false;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "QOBJ", 4)) {
        backFlagsEntered = false;
        result.push_back(QuestObjective());
        result.back().index = *reinterpret_cast<const int16_t*>(data);
      } else if (!std::memcmp(type, "FNAM", 4) && result.size() != 0 &&
                 backFlagsEntered == false) {
        result.back().flags = *reinterpret_cast<const int32_t*>(data);
        backFlagsEntered = true;
      } else if (!std::memcmp(type, "NNAM", 4) && result.size() != 0) {
        result.back().nodeName = data;
      } else if (!std::memcmp(type, "QSTA", 4) && result.size() != 0) {
        result.back().questTargets.push_back(
          *reinterpret_cast<const QuestObjective::QuestTarget*>(data));
      }
    },
    compressedFieldsCache);
  return result;
}

// A log entry is QSDT, then its CTDA conditions (each with its CIS1/CIS2
// string parameters), then CNAM, its text. CTDA also comes before the
// stages (the quest's dialogue and event conditions), in an objective's
// targets and in an alias, so a field belongs to a log entry only between
// its QSDT and the next stage, objective or alias.
std::vector<QUST::QuestStage> QUST::GetQuestStages(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  std::vector<QuestStage> result;
  QuestStage::QuestLogEntry* entry = nullptr;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "INDX", 4)) {
        result.push_back(QuestStage());
        result.back().journalIndex =
          reinterpret_cast<const QuestStage::JournalIndex*>(data);
        entry = nullptr;
      } else if (!std::memcmp(type, "QSDT", 4) && !result.empty()) {
        result.back().logEntries.push_back(QuestStage::QuestLogEntry());
        entry = &result.back().logEntries.back();
        entry->logFlags =
          *reinterpret_cast<const QuestStage::QuestLogEntry::LogFlags*>(data);
      } else if (!std::memcmp(type, "QOBJ", 4) ||
                 !std::memcmp(type, "ANAM", 4) ||
                 !std::memcmp(type, "ALST", 4) ||
                 !std::memcmp(type, "ALLS", 4)) {
        entry = nullptr;
      } else if (!entry) {
        return;
      } else if (!std::memcmp(type, "CTDA", 4)) {
        if (dataSize >= sizeof(CTDA)) {
          ConditionRecord condition;
          std::memcpy(&condition.ctda, data, sizeof(CTDA));
          entry->conditions.push_back(std::move(condition));
        }
      } else if (!std::memcmp(type, "CIS1", 4)) {
        if (!entry->conditions.empty()) {
          entry->conditions.back().firstStringParameter =
            ReadZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "CIS2", 4)) {
        if (!entry->conditions.empty()) {
          entry->conditions.back().secondStringParameter =
            ReadZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "CNAM", 4)) {
        entry->journalEntry = data;
      }
    },
    compressedFieldsCache);
  return result;
}

namespace {
std::string ReadLenString(const uint8_t*& p)
{
  const uint16_t length = *reinterpret_cast<const uint16_t*>(p);
  p += 2;
  std::string result(reinterpret_cast<const char*>(p), length);
  p += length;
  return result;
}
}

// The layout after the scripts, as the game writes a quest's VMAD:
//   int8 version, uint16 fragment count, lenstring fragment file,
//   per fragment: uint16 stage, int16 unused, int32 log entry index,
//     int8 unused, lenstring script, lenstring function,
//   uint16 alias count,
//   per alias: the object union (8 bytes, laid out by the object format),
//     int16 version, int16 object format, uint16 script count, the scripts.
// Measured on Skyrim.esm: all 974 quests with a VMAD read to their last byte.
QUST::Fragments QUST::GetFragments(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Fragments result;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (std::memcmp(type, "VMAD", 4) != 0) {
        return;
      }
      const auto begin = reinterpret_cast<const uint8_t*>(data);
      const auto end = begin + dataSize;
      const uint16_t objFormat =
        *reinterpret_cast<const uint16_t*>(begin + 2);
      const uint16_t scriptCount =
        *reinterpret_cast<const uint16_t*>(begin + 4);
      std::vector<Script> scripts(scriptCount);
      const uint8_t* p =
        utils::FillScriptArray(begin + 6, scripts, objFormat);
      if (p >= end) {
        return;
      }

      p += 1; // version
      const uint16_t fragmentCount = *reinterpret_cast<const uint16_t*>(p);
      p += 2;
      ReadLenString(p); // the fragment file
      for (uint16_t i = 0; i < fragmentCount; ++i) {
        StageFragment fragment;
        fragment.stage = *reinterpret_cast<const uint16_t*>(p);
        p += 4;
        fragment.logIndex = *reinterpret_cast<const int32_t*>(p);
        p += 5;
        fragment.scriptName = ReadLenString(p);
        fragment.fragmentName = ReadLenString(p);
        result.stages.push_back(std::move(fragment));
      }

      const uint16_t aliasCount = *reinterpret_cast<const uint16_t*>(p);
      p += 2;
      for (uint16_t i = 0; i < aliasCount; ++i) {
        AliasScripts alias;
        alias.aliasId = objFormat == 1
          ? *reinterpret_cast<const int16_t*>(p + 4)
          : *reinterpret_cast<const int16_t*>(p + 2);
        p += 8;
        alias.scriptData.version = *reinterpret_cast<const int16_t*>(p);
        alias.scriptData.objFormat =
          *reinterpret_cast<const int16_t*>(p + 2);
        const uint16_t aliasScriptCount =
          *reinterpret_cast<const uint16_t*>(p + 4);
        p += 6;
        alias.scriptData.scripts.resize(aliasScriptCount);
        p = utils::FillScriptArray(p, alias.scriptData.scripts,
                                   alias.scriptData.objFormat);
        result.aliases.push_back(std::move(alias));
      }
    },
    compressedFieldsCache);

  return result;
}

QUST::Data QUST::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;

  int questStageID = -1;
  int questLogEntryID = -1;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "EDID", 4)) {
        result.editorId = data;
      } else if (!std::memcmp(type, "VMAD", 4)) {
        GetScriptData(&result.scriptData, compressedFieldsCache);
      } else if (!std::memcmp(type, "FULL", 4)) {
        result.questName = data;
      } else if (!std::memcmp(type, "DNAM", 4)) {
        result.questData = reinterpret_cast<const QuestData*>(data);
      } else if (!std::memcmp(type, "ENAM", 4)) {
        result.eventName = data;
      } else if (!std::memcmp(type, "QTGL", 4)) {
        result.displayGlobals = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "FLTR", 4)) {
        result.objectWindowFilter = data;
      } else if (!std::memcmp(type, "QuestObjectives", 4)) {
        result.nextAliasId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "ANAM", 4)) {
        result.nextAliasId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "Aliases", 4)) {
        result.nextAliasId = *reinterpret_cast<const uint32_t*>(data);
      }
    },
    compressedFieldsCache);

  result.questStages = GetQuestStages(compressedFieldsCache);
  result.questObjectives = GetQuestObjectives(compressedFieldsCache);
  result.aliases = GetQuestAliases(compressedFieldsCache);

  return result;
}

}
