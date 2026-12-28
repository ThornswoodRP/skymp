#include "DumpFunctions.h"
#include "FunctionsDumpFactory.h"
#include "FunctionsDumpScripts.h"
#include "Hooks.h"
#include "archives/JsonOutputArchive.h"
#include "papyrus-vm/Reader.h"
#include "papyrus-vm/Utils.h" // Utils::stricmp
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
// The compiled script of a class as the game itself opens it: from the
// Scripts folder or from an archive, whichever the game's own order picks.
std::optional<FunctionsDumpScripts::Script> LoadScript(
  const std::string& className)
{
  RE::BSResourceNiBinaryStream stream("Scripts\\" + className + ".pex");
  if (!stream.good()) {
    return std::nullopt;
  }

  std::vector<uint8_t> bytes;
  uint8_t byte = 0;
  while (stream.get(byte)) {
    bytes.push_back(byte);
  }
  if (bytes.empty()) {
    throw std::runtime_error("The script of " + className + " is empty");
  }

  Reader reader(std::vector<std::vector<uint8_t>>{ bytes });
  for (const auto& pex : reader.GetSourceStructures()) {
    for (const auto& object : pex->objectTable) {
      if (Utils::stricmp(object.NameIndex.data(), className.data())) {
        continue;
      }
      FunctionsDumpScripts::Script script;
      script.parent = object.parentClassName;
      for (const auto& state : object.states) {
        if (!state.name.empty()) {
          continue;
        }
        for (const auto& [name, info] : state.functions) {
          FunctionsDumpScripts::ScriptFunction function{ name, info.returnType,
                                                         {} };
          for (const auto& param : info.params) {
            function.params.push_back({ param.name, param.type });
          }
          script.functions.push_back(std::move(function));
        }
      }
      return script;
    }
  }
  throw std::runtime_error("The script of " + className +
                           " holds another class");
}
}

void DumpFunctions::Run()
{
  try {
    RunImpl(Hooks::GetBoundNatives());
  } catch (std::exception& e) {
    spdlog::error("DumpFunctions::Run: nothing was written: {}", e.what());
    if (auto c = RE::ConsoleLog::GetSingleton())
      c->Print("DumpFunctions::Run: %s", e.what());
  }
}

void DumpFunctions::RunImpl(
  const std::vector<
    std::tuple<std::string, std::string, RE::BSScript::IFunction*, uintptr_t,
               uintptr_t, uintptr_t>>& data)
{
  FunctionsDumpFormat::Root root = FunctionsDumpFactory::Create(data);

  const auto report = FunctionsDumpScripts::Complete(root, LoadScript);
  if (report.scriptsRead == 0) {
    throw std::runtime_error("The game gave none of the scripts");
  }

  JsonOutputArchive archive;
  root.Serialize(archive);

  std::filesystem::path dir = "Data\\Platform\\Output";
  std::filesystem::create_directories(dir);
  auto p = dir / "FunctionsDump.txt";
  std::ofstream file(p);
  file << archive.j.dump(2) << std::endl;
  if (!file) {
    throw std::runtime_error("Could not write " + p.string());
  }

  // Thornswood #9061. One run of the game makes this file, so the log says
  // whether it is whole before anybody closes the game.
  spdlog::info("DumpFunctions::Run: wrote {} classes and {} functions to {}, "
               "from {} scripts",
               root.types.size(), data.size(), p.string(), report.scriptsRead);
  for (const auto& name : report.withoutScript) {
    spdlog::warn("DumpFunctions::Run: no script for {}, so no parent", name);
  }
  for (const auto& name : report.undeclared) {
    spdlog::warn("DumpFunctions::Run: {} is not in its script, so its "
                 "arguments have no names",
                 name);
  }
}
