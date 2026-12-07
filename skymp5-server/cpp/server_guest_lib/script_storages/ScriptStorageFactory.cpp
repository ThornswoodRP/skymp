#include "ScriptStorageFactory.h"

#include <filesystem>

std::shared_ptr<IScriptStorage> ScriptStorageFactory::Create(
  nlohmann::json serverSettings)
{

  std::vector<std::shared_ptr<IScriptStorage>> scriptStorages;

  // A name found in an earlier storage wins over the same name in a later one
  // (CombinedScriptStorage::GetScriptPex). data/scripts is the engine's own
  // build and comes first, so the fork's ActiveMagicEffect is the one used
  // even though the game's script archive carries one of the same name. The
  // game's and the mods' scripts follow, from "scriptFolders" and then from
  // "archives", and the built in base type scripts last.
  AddDirectory(scriptStorages, serverSettings);
  AddFolders(scriptStorages, serverSettings);
  AddBsa(scriptStorages, serverSettings);
  AddAssets(scriptStorages, serverSettings);

  return std::dynamic_pointer_cast<IScriptStorage>(
    std::make_shared<CombinedScriptStorage>(scriptStorages));
}

std::string ScriptStorageFactory::ResolveArchivePath(
  const std::string& pathFromConfigStr, const std::string& dataDir)
{
  std::filesystem::path pathFromConfig = pathFromConfigStr;

  if (pathFromConfig.is_absolute()) {
    return pathFromConfig.string();
  } else {
    return (dataDir / pathFromConfig).string();
  }
}

void ScriptStorageFactory::AddDirectory(
  std::vector<std::shared_ptr<IScriptStorage>>& storages,
  nlohmann::json& serverSettings)
{
  std::string dataDir = serverSettings["dataDir"];

  storages.push_back(std::make_shared<DirectoryScriptStorage>(
    (std::filesystem::path(dataDir) / "scripts").string()));
}

// THORNSWOOD (Thornswood #5035). Folders of compiled scripts, named by the
// "scriptFolders" setting, each resolved the way an archive is (relative to
// dataDir, or absolute). The game's and the mods' scripts reach the server
// this way as loose files: the game reads them out of many archives and a
// Scripts folder, a later one winning, and the server is given that result
// laid out in one folder, so it never has to repeat the game's order. Before
// this the server could load only its own built in scripts and data/scripts,
// and every game script a placed reference carried was skipped with "not
// found in the script storage". A folder the setting names that is not there
// stops the server at start, the way a named archive that is not there does,
// so a deploy that forgot to lay it out is not a server that silently runs no
// game script.
void ScriptStorageFactory::AddFolders(
  std::vector<std::shared_ptr<IScriptStorage>>& storages,
  nlohmann::json& serverSettings)
{
  if (!serverSettings.contains("scriptFolders")) {
    return;
  }

  const auto& folders = serverSettings.at("scriptFolders");
  if (!folders.is_array()) {
    throw std::runtime_error(
      "scriptFolders in the server settings must be an array of folders");
  }

  std::string dataDir = serverSettings["dataDir"];

  for (auto& folder : folders) {
    if (!folder.is_string()) {
      throw std::runtime_error(
        "scriptFolders in the server settings must hold only folder paths");
    }
    std::string folderPath =
      ResolveArchivePath(folder.get<std::string>(), dataDir);
    if (!std::filesystem::is_directory(folderPath)) {
      throw std::runtime_error("Script folder '" + folderPath +
                               "' named by scriptFolders doesn't exist");
    }
    storages.push_back(std::make_shared<DirectoryScriptStorage>(folderPath));
  }
}

void ScriptStorageFactory::AddAssets(
  std::vector<std::shared_ptr<IScriptStorage>>& storages, nlohmann::json&)
{
  storages.push_back(std::make_shared<AssetsScriptStorage>());
}

void ScriptStorageFactory::AddBsa(
  std::vector<std::shared_ptr<IScriptStorage>>& storages,
  nlohmann::json& serverSettings)
{
  std::string dataDir = serverSettings["dataDir"];

  if (serverSettings.contains("archives") &&
      serverSettings.at("archives").is_array()) {
    for (auto& archive : serverSettings.at("archives")) {
      std::string archivePath =
        ResolveArchivePath(archive.get<std::string>(), dataDir);
      storages.push_back(
        std::make_shared<BsaArchiveScriptStorage>(archivePath.data()));
    }
  }
}
