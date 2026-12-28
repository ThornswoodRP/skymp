#include "CastDurations.h"

#include <cmath>

// THORNSWOOD PATCH (Thornswood #2848). See CastDurations.h.

namespace {
float Checked(float mult)
{
  return (std::isfinite(mult) && mult > 0.f) ? mult : 1.f;
}
}

CastDurations& CastDurations::GetSingleton()
{
  static CastDurations instance;
  return instance;
}

void CastDurations::SetEvery(uint32_t casterFormId, uint32_t every,
                             float mult)
{
  std::lock_guard l(m);
  if (every == 0) {
    rules.erase(casterFormId);
    if (!HasRuleLocked(casterFormId)) {
      ForgetCasts(casterFormId);
    }
    return;
  }
  auto& rule = rules[casterFormId];
  rule.every = every;
  rule.mult = Checked(mult);
}

void CastDurations::SetSchool(uint32_t casterFormId, uint32_t school,
                              float mult)
{
  std::lock_guard l(m);
  const Key key{ casterFormId, school };
  const float checked = Checked(mult);
  if (checked == 1.f) {
    schools.erase(key);
    if (!HasRuleLocked(casterFormId)) {
      ForgetCasts(casterFormId);
    }
    return;
  }
  schools[key] = checked;
}

bool CastDurations::HasRule(uint32_t casterFormId) const
{
  std::lock_guard l(m);
  return HasRuleLocked(casterFormId);
}

bool CastDurations::HasRuleLocked(uint32_t casterFormId) const
{
  if (rules.count(casterFormId)) {
    return true;
  }
  auto it = schools.lower_bound(Key{ casterFormId, 0 });
  return it != schools.end() && it->first.first == casterFormId;
}

void CastDurations::ForgetCasts(uint32_t casterFormId)
{
  for (auto it = latest.begin(); it != latest.end();) {
    it = it->first.first == casterFormId ? latest.erase(it) : std::next(it);
  }
  for (auto it = startedSinceCast.begin(); it != startedSinceCast.end();) {
    it = it->first.first == casterFormId ? startedSinceCast.erase(it)
                                         : std::next(it);
  }
}

float CastDurations::OnOwnCast(uint32_t casterFormId, uint32_t spellFormId,
                               bool holds, std::vector<Started>* started,
                               uint32_t school)
{
  std::lock_guard l(m);
  if (started) {
    started->clear();
  }
  if (!HasRuleLocked(casterFormId)) {
    return 1.f;
  }
  const Key key{ casterFormId, spellFormId };

  auto startedIt = startedSinceCast.find(key);
  if (startedIt != startedSinceCast.end()) {
    if (started) {
      *started = std::move(startedIt->second);
    }
    startedSinceCast.erase(startedIt);
  }

  float mult = 1.f;
  auto ruleIt = rules.find(casterFormId);
  if (holds && ruleIt != rules.end()) {
    auto& rule = ruleIt->second;
    ++rule.counted;
    if (rule.counted >= rule.every) {
      rule.counted = 0;
      mult = rule.mult;
    }
  }
  if (holds && school) {
    auto schoolIt = schools.find(Key{ casterFormId, school });
    if (schoolIt != schools.end()) {
      mult *= schoolIt->second;
    }
  }
  latest[key] = mult;
  return mult;
}

void CastDurations::OnPlayedCast(uint32_t casterFormId, uint32_t spellFormId,
                                 float mult)
{
  std::lock_guard l(m);
  latest[Key{ casterFormId, spellFormId }] = Checked(mult);
}

float CastDurations::OnEffectStart(uint32_t casterFormId,
                                   uint32_t spellFormId, uint32_t targetFormId,
                                   uint16_t uniqueId, float gameDuration)
{
  std::lock_guard l(m);
  const Key key{ casterFormId, spellFormId };
  if (HasRuleLocked(casterFormId)) {
    startedSinceCast[key].push_back(
      Started{ targetFormId, uniqueId, gameDuration });
  }
  auto it = latest.find(key);
  return it == latest.end() ? 1.f : it->second;
}

void CastDurations::Clear()
{
  std::lock_guard l(m);
  rules.clear();
  schools.clear();
  latest.clear();
  startedSinceCast.clear();
}
