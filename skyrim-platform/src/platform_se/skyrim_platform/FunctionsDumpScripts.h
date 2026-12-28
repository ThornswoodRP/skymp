#pragma once
#include "FunctionsDumpFormat.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

// Thornswood #9061. The game binds native functions one by one, and a bound
// function does not say what its class extends, what its arguments are
// called, or anything of a class that has no native of its own. The compiled
// scripts do. This puts what they say into the dump, so the typings made from
// it have every class they name and know that an Actor is an ObjectReference.
//
// Plain data only, no game types, so
// misc/tests/node/test_functions_dump_native.cpp builds it anywhere.
namespace FunctionsDumpScripts {

struct Param
{
  std::string name;
  std::string type;
};

struct ScriptFunction
{
  std::string name;
  std::string returnType;
  std::vector<Param> params;
};

struct Script
{
  std::string parent;
  std::vector<ScriptFunction> functions;
};

// The script of a class as the game loads it, or nothing when it has none.
using FindScript = std::function<std::optional<Script>(const std::string&)>;

struct Report
{
  size_t scriptsRead = 0;
  // Classes the game has no script for: listed, but with no parent.
  std::vector<std::string> withoutScript;
  // Bound functions their script does not declare. They keep the names the
  // game gives arguments, param1 and so on.
  std::vector<std::string> undeclared;
};

// Papyrus does not tell upper case from lower case.
inline std::string Lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

// A module by its file name. The folder it was loaded from is the machine's
// own, and the dump is committed to a public repository.
inline std::string ModuleFileName(const std::string& path)
{
  const auto slash = path.find_last_of("\\/");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

inline void NameFromScript(FunctionsDumpFormat::Function& function,
                           const ScriptFunction& declared)
{
  function.returnType.pexTypeName = declared.returnType;
  const size_t n = std::min(declared.params.size(), function.arguments.size());
  for (size_t i = 0; i < n; ++i) {
    function.arguments[i].name = declared.params[i].name;
    function.arguments[i].type.pexTypeName = declared.params[i].type;
  }
}

inline Report Complete(FunctionsDumpFormat::Root& root, const FindScript& find)
{
  Report report;

  std::map<std::string, std::string> listed; // lower case, as listed
  std::deque<std::string> queue;
  for (const auto& [name, type] : root.types) {
    listed.emplace(Lower(name), name);
    queue.push_back(name);
  }

  std::set<std::string> seen;
  while (!queue.empty()) {
    const std::string name = queue.front();
    queue.pop_front();
    if (!seen.insert(Lower(name)).second) {
      continue;
    }
    const std::string key = listed.emplace(Lower(name), name).first->second;
    auto& type = root.types[key];

    const auto script = find(key);
    if (script) {
      ++report.scriptsRead;
      if (!script->parent.empty()) {
        type.parent = script->parent;
        queue.push_back(script->parent);
      }
    } else {
      report.withoutScript.push_back(key);
    }

    for (auto* functions : { &type.globalFunctions, &type.memberFunctions }) {
      for (auto& function : *functions) {
        if (script) {
          const auto declared = std::find_if(
            script->functions.begin(), script->functions.end(),
            [&](const ScriptFunction& f) {
              return Lower(f.name) == Lower(function.name);
            });
          if (declared != script->functions.end()) {
            NameFromScript(function, *declared);
          } else {
            report.undeclared.push_back(key + "." + function.name);
          }
        }
        if (function.returnType.objectTypeName) {
          queue.push_back(*function.returnType.objectTypeName);
        }
        for (const auto& argument : function.arguments) {
          if (argument.type.objectTypeName) {
            queue.push_back(*argument.type.objectTypeName);
          }
        }
      }
    }
  }

  // The typings are told apart by case, so a class goes by one spelling.
  auto respell = [&](std::optional<std::string>& name) {
    if (name) {
      name = listed.at(Lower(*name));
    }
  };
  for (auto& [name, type] : root.types) {
    respell(type.parent);
    for (auto* functions : { &type.globalFunctions, &type.memberFunctions }) {
      for (auto& function : *functions) {
        respell(function.returnType.objectTypeName);
        for (auto& argument : function.arguments) {
          respell(argument.type.objectTypeName);
        }
      }
    }
  }

  return report;
}
}
