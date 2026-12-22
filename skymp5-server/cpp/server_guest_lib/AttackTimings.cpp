#include "AttackTimings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

std::string AttackTimings::Key(std::string_view text)
{
  std::string key(text);
  for (auto& c : key) {
    c = c == '/'
      ? '\\'
      : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return key;
}

namespace {
AttackTiming ReadRow(const nlohmann::json& row, const std::string& where)
{
  if (!row.is_object() || !row.contains("length") ||
      !row["length"].is_number() || !row.contains("hits") ||
      !row["hits"].is_array() || !row.contains("speed") ||
      !row["speed"].is_string()) {
    throw std::runtime_error("Attack timings: " + where +
                             " needs a length, its hits and a speed");
  }
  AttackTiming timing;
  const auto speed = row["speed"].get<std::string>();
  if (speed != "weapon" && speed != "clip") {
    throw std::runtime_error("Attack timings: " + where +
                             " has a speed that is neither weapon nor clip");
  }
  timing.atWeaponSpeed = speed == "weapon";
  timing.length = row["length"].get<float>();
  if (!std::isfinite(timing.length) || timing.length <= 0.f) {
    throw std::runtime_error("Attack timings: " + where +
                             " has no length above zero");
  }
  for (const auto& hit : row["hits"]) {
    if (!hit.is_number()) {
      throw std::runtime_error("Attack timings: " + where +
                               " has a hit that is no number");
    }
    const float at = hit.get<float>();
    if (!std::isfinite(at) || at < 0.f || at > timing.length ||
        (!timing.hits.empty() && at < timing.hits.back())) {
      throw std::runtime_error("Attack timings: " + where +
                               " has a hit outside its length or out of "
                               "order");
    }
    timing.hits.push_back(at);
  }
  return timing;
}

bool IsHand(const std::string& hand)
{
  if (hand == AttackTimings::kAnyHand) {
    return true;
  }
  return std::find(std::begin(AttackTimings::kHands),
                   std::end(AttackTimings::kHands),
                   hand) != std::end(AttackTimings::kHands);
}
}

void AttackTimings::Replace(const nlohmann::json& table)
{
  if (!table.is_object()) {
    throw std::runtime_error("Attack timings must be an object of projects");
  }
  decltype(byProject) read;
  for (const auto& [project, events] : table.items()) {
    if (project.empty() || !events.is_object()) {
      throw std::runtime_error("Attack timings: project '" + project +
                               "' must name an object of events");
    }
    auto& into = read[Key(project)];
    for (const auto& [event, hands] : events.items()) {
      const std::string where = project + " " + event;
      if (event.empty() || !hands.is_object() || hands.empty()) {
        throw std::runtime_error("Attack timings: " + where +
                                 " must name an object of hands");
      }
      if (into.count(Key(event))) {
        throw std::runtime_error("Attack timings: " + where +
                                 " is named twice");
      }
      auto& rows = into[Key(event)];
      for (const auto& [hand, row] : hands.items()) {
        if (!IsHand(hand)) {
          throw std::runtime_error("Attack timings: " + where +
                                   " names no hand '" + hand + "'");
        }
        rows.emplace(hand, ReadRow(row, where + " " + hand));
      }
    }
  }
  byProject.swap(read);
}

const AttackTiming* AttackTimings::Find(std::string_view project,
                                        std::string_view event,
                                        std::string_view hand) const
{
  const auto p = byProject.find(Key(project));
  if (p == byProject.end()) {
    return nullptr;
  }
  const auto e = p->second.find(Key(event));
  if (e == p->second.end()) {
    return nullptr;
  }
  auto h = e->second.find(std::string(hand));
  if (h == e->second.end()) {
    h = e->second.find(kAnyHand);
  }
  return h == e->second.end() ? nullptr : &h->second;
}
