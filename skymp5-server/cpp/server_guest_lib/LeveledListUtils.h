#pragma once
#include "libespm/Combiner.h"
#include "libespm/espm.h"
#include <cstdint>
#include <map>
#include <vector>

class LeveledListUtils
{
public:
  struct Entry
  {
    uint32_t formId = 0;
    uint32_t count = 0;
  };

  // The level every character counts as when the server evaluates a leveled
  // list (Thornswood: MpObjectReference and PapyrusObjectReference both pass
  // it, so it is said once here)
  static constexpr uint32_t kPlayerCharacterLevel = 1;

  // It seems that pcLevel=0 makes it thinking that pcLevel=maximum possible pc
  // level
  static std::vector<Entry> EvaluateList(
    const espm::CombineBrowser& br, const espm::LookupResult& lookupRes,
    uint32_t pcLevel = 0, uint8_t* chanceNoneOverride = nullptr);

  static std::map<uint32_t, uint32_t> EvaluateListRecurse(
    const espm::CombineBrowser& br, const espm::LookupResult& lookupRes,
    uint32_t countMult = 1, uint32_t pcLevel = 0,
    uint8_t* chanceNoneOverride = nullptr);

  static std::vector<uint32_t> EvaluateTemplateChain(
    const espm::CombineBrowser& br, const espm::LookupResult& headNpc,
    uint32_t pcLevel);

  // THORNSWOOD (Thornswood #9465). Whether a template chain an actor saved
  // is still one its base makes: it starts at the base, each NPC's template
  // is the next element or a leveled list that can draw it, and it stops
  // only where EvaluateTemplateChain stops (no template, or a template no
  // plugin has). A plugin that changes a
  // placed actor's base, or an NPC's template, leaves a saved chain that
  // fails this, and the chain is evaluated again.
  static bool TemplateChainHolds(const espm::CombineBrowser& br,
                                 uint32_t baseId,
                                 const std::vector<uint32_t>& chain);

private:
  static bool ListCanDraw(const espm::CombineBrowser& br,
                          const espm::LookupResult& list, uint32_t target,
                          int depth);

  static const espm::NPC_* ConvertToNpc(
    const espm::LookupResult& lookupResult);

  static uint32_t GetBaseTemplateId(const espm::NPC_* cursor, uint32_t fileIdx,
                                    const espm::CombineBrowser& browser);

  static void UpdateCursorAndResult(uint32_t templateId,
                                    espm::LookupResult& templateResult,
                                    const espm::NPC_*& cursor,
                                    uint32_t& cursorFileIdx,
                                    std::vector<uint32_t>& result,
                                    const espm::CombineBrowser& browser,
                                    uint32_t pcLevel);

  static uint32_t EvaluateAndSelectNpcId(
    const espm::CombineBrowser& browser,
    const espm::LookupResult& templateResult, uint32_t pcLevel);
};
