#include "TestUtils.hpp"
#include "script_storages/ScriptStorageFactory.h"
#include <catch2/catch_all.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// THORNSWOOD (Thornswood #5035). The game's and the mods' compiled scripts
// reach the server as loose files in the folders the "scriptFolders" setting
// names. Before it, the server's storage held only its built in scripts and
// data/scripts, so every game script on a placed reference was skipped with
// "not found in the script storage".

namespace script_folders_test {

using Catch::Matchers::ContainsSubstring;

struct Folders
{
  std::filesystem::path root = std::filesystem::temp_directory_path() /
    ("thornswood-script-folders-" +
     std::to_string(
       std::chrono::steady_clock::now().time_since_epoch().count()));

  Folders()
  {
    Put("data/scripts/ActiveMagicEffect.pex", "the engine's own");
    Put("game/ActiveMagicEffect.pex", "the game's");
    Put("game/TrapLever.pex", "a lever");
    Put("game/notascript.txt", "not a script");
    Put("mods/TrapLever.pex", "a mod's lever");
  }

  ~Folders() { std::filesystem::remove_all(root); }

  void Put(const std::string& relative, const std::string& text)
  {
    auto path = root / relative;
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
  }

  nlohmann::json Settings() const
  {
    return nlohmann::json{ { "dataDir", (root / "data").string() } };
  }
};

std::string Text(const std::vector<uint8_t>& bytes)
{
  return std::string(bytes.begin(), bytes.end());
}

bool Lists(IScriptStorage& storage, const std::string& name)
{
  return storage.ListScripts(false).count(
           CIString{ name.begin(), name.end() }) > 0;
}

}

TEST_CASE("scriptFolders give the server the game's scripts",
          "[ScriptStorage]")
{
  using namespace script_folders_test;
  Folders folders;

  auto settings = folders.Settings();
  settings["scriptFolders"] = { (folders.root / "game").string() };
  auto storage = ScriptStorageFactory::Create(settings);

  REQUIRE(Lists(*storage, "TrapLever"));
  REQUIRE(Lists(*storage, "traplever"));
  REQUIRE(Text(storage->GetScriptPex("TrapLever")) == "a lever");
  REQUIRE_FALSE(Lists(*storage, "notascript"));

  // data/scripts is the engine's own build and wins over the game's script
  // of the same name.
  REQUIRE(Text(storage->GetScriptPex("ActiveMagicEffect")) ==
          "the engine's own");

  // The built in base type scripts are still there behind them.
  REQUIRE(Lists(*storage, "ObjectReference"));
}

TEST_CASE("scriptFolders are read in the order they are named, relative to "
          "dataDir",
          "[ScriptStorage]")
{
  using namespace script_folders_test;
  Folders folders;

  auto settings = folders.Settings();
  settings["scriptFolders"] = { "../mods", "../game" };
  auto storage = ScriptStorageFactory::Create(settings);

  REQUIRE(Text(storage->GetScriptPex("TrapLever")) == "a mod's lever");
}

TEST_CASE("Without scriptFolders the server has no game script",
          "[ScriptStorage]")
{
  using namespace script_folders_test;
  Folders folders;

  auto storage = ScriptStorageFactory::Create(folders.Settings());

  REQUIRE_FALSE(Lists(*storage, "TrapLever"));
  REQUIRE(Lists(*storage, "ActiveMagicEffect"));
}

TEST_CASE("A script folder that is not there stops the server",
          "[ScriptStorage]")
{
  using namespace script_folders_test;
  Folders folders;

  auto settings = folders.Settings();
  settings["scriptFolders"] = { (folders.root / "nowhere").string() };
  REQUIRE_THROWS_WITH(ScriptStorageFactory::Create(settings),
                      ContainsSubstring("named by scriptFolders doesn't "
                                        "exist"));

  settings["scriptFolders"] = (folders.root / "game").string();
  REQUIRE_THROWS_WITH(ScriptStorageFactory::Create(settings),
                      ContainsSubstring("must be an array"));

  settings["scriptFolders"] = { 5 };
  REQUIRE_THROWS_WITH(ScriptStorageFactory::Create(settings),
                      ContainsSubstring("must hold only folder paths"));
}
