#pragma once
#include <cstdint>
#include <optional>
#include <simdjson.h>
#include <string>

struct AnimationData
{
  // TODO: get rid of FromJson method in favor of archives
  static AnimationData FromJson(const simdjson::dom::element& element);

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("animEventName", animEventName)
      .Serialize("numChanges", numChanges)
      .Serialize("aimedAt", aimedAt);
  }

  std::string animEventName;
  uint32_t numChanges = 0;
  // THORNSWOOD (Thornswood #10192). Whom a server NPC's shot is aimed at, by
  // the server's form id, on the event that lets the arrow go. Each game
  // plays the shot on its own copy of the archer, and that copy can't know.
  std::optional<uint32_t> aimedAt;
};
