#pragma once
#include "RecordHeader.h"

#pragma pack(push, 1)

namespace espm {

// THORNSWOOD (Thornswood #8376). A global variable: one number the whole game
// shares, read by conditions (GetGlobalValue, and a condition that compares
// with a global) and by scripts (GlobalVariable.GetValue and SetValue).
class GLOB final : public espm::RecordHeader
{
public:
  static constexpr auto kType = "GLOB";

  struct Data
  {
    const char* editorId = "";
    // FNAM: 's' short, 'l' long, 'f' float.
    char valueType = 'f';
    // FLTV: the value the game starts with, a float whatever the type.
    float value = 0.f;
  };

  Data GetData(CompressedFieldsCache& compressedFieldsCache) const noexcept;
};

static_assert(sizeof(GLOB) == sizeof(espm::RecordHeader));

}

#pragma pack(pop)
