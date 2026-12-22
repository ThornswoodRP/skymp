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
    for (const auto& [event, row] : events.items()) {
      const std::string where = project + " " + event;
      if (event.empty() || !row.is_object() || !row.contains("length") ||
          !row["length"].is_number() || !row.contains("hits") ||
          !row["hits"].is_array()) {
        throw std::runtime_error("Attack timings: " + where +
                                 " needs a length and its hits");
      }
      AttackTiming timing;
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
      if (!into.emplace(Key(event), std::move(timing)).second) {
        throw std::runtime_error("Attack timings: " + where +
                                 " is named twice");
      }
    }
  }
  byProject.swap(read);
}

const AttackTiming* AttackTimings::Find(std::string_view project,
                                        std::string_view event) const
{
  const auto p = byProject.find(Key(project));
  if (p == byProject.end()) {
    return nullptr;
  }
  const auto e = p->second.find(Key(event));
  return e == p->second.end() ? nullptr : &e->second;
}
