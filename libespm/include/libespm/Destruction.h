#pragma once
#include "RecordHeader.h"
#include <cstdint>
#include <string>
#include <vector>

namespace espm {

// THORNSWOOD (Thornswood #8582). A base record's destruction data: the DEST
// subrecord and each stage after it (DSTD, its model DMDL, DSTF closing the
// stage). Skyrim keeps it on activators, doors, containers, lights, moveable
// statics and the like: a hanging oil lamp falls and an oil pool burns by
// its stages. Form ids are as the record holds them (its own plugin's master
// list); BrowserInfo::ToGlobalId makes them ids LookupById takes.
struct DestructionStage
{
  enum Flags : uint8_t
  {
    CapDamage = 0x1,
    Disable = 0x2,
    Destroy = 0x4,
    IgnoreExternalDamage = 0x8
  };

  // The stage starts once the object's health is at or below this share of
  // its full health (100 is a stage entered at the first damage).
  uint8_t healthPercent = 0;
  // Which stage this is: 0 is the first damaged stage, the undamaged object
  // having none (a reference reports stage index + 1 to Papyrus).
  uint8_t index = 0;
  uint8_t modelDamageStage = 0;
  uint8_t flags = 0;
  int32_t selfDamagePerSecond = 0;
  uint32_t explosion = 0;
  uint32_t debris = 0;
  int32_t debrisCount = 0;
  std::string model;
};

struct DestructionData
{
  // Whether the record carries a DEST at all.
  bool present = false;
  int32_t health = 0;
  uint8_t count = 0;
  uint8_t flags = 0;
  std::vector<DestructionStage> stages;
};

DestructionData GetDestructionData(
  const RecordHeader* rec, CompressedFieldsCache& compressedFieldsCache);

}
