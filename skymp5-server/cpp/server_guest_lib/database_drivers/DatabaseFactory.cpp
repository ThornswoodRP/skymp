#include "DatabaseFactory.h"

#include <memory>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "FileDatabase.h"
#include "FormDesc.h"
#include "ZipDatabase.h"
#include "utils/StableIds.h"
#include <database_drivers/MongoDatabase.h>
#include <fstream>
#include <iterator>

namespace {
std::string ReadUriFile(const std::string& path)
{
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    throw std::runtime_error("databaseUriFile '" + path +
                             "' could not be read");
  }
  std::string text((std::istreambuf_iterator<char>(stream)),
                   std::istreambuf_iterator<char>());
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    throw std::runtime_error("databaseUriFile '" + path + "' is empty");
  }
  const auto last = text.find_last_not_of(" \t\r\n");
  return text.substr(first, last - first + 1);
}
}

std::shared_ptr<DatabaseFactory::Database> DatabaseFactory::Create(
  nlohmann::json settings, std::shared_ptr<spdlog::logger> logger,
  const espm::LoadOrder& loadOrder)
{
  auto stableIds = MakeStableIds(settings, logger, loadOrder);
  return Create(std::move(settings), std::move(logger), stableIds);
}

std::shared_ptr<const StableIds> DatabaseFactory::MakeStableIds(
  const nlohmann::json& settings,
  const std::shared_ptr<spdlog::logger>& logger,
  const espm::LoadOrder& loadOrder)
{
  std::vector<std::string> forgetPlugins;
  if (settings.count("forgetPlugins")) {
    forgetPlugins =
      settings.at("forgetPlugins").get<std::vector<std::string>>();
    for (const auto& name : forgetPlugins) {
      logger->warn("forgetPlugins: what the saves hold from {} is dropped as "
                   "each form is loaded",
                   name);
    }
  }
  // The server's first start point, where a character goes when every
  // place their save gives them is a forgotten plugin's (Thornswood #9569).
  // startPoints[0] is { pos, worldOrCell, angleZ }, worldOrCell an id such
  // as "0x3c", as the gamemode's settings write it.
  std::optional<StableIds::Place> startPoint;
  if (!forgetPlugins.empty() && settings.count("startPoints") &&
      settings.at("startPoints").is_array() &&
      !settings.at("startPoints").empty()) {
    const auto& first = settings.at("startPoints").at(0);
    const auto& where = first.at("worldOrCell");
    const uint32_t id = where.is_string()
      ? static_cast<uint32_t>(std::stoul(where.get<std::string>(), nullptr, 0))
      : where.get<uint32_t>();
    StableIds::Place place;
    place.cellOrWorld = FormDesc::FromFormId(id, loadOrder).ToString();
    const auto& pos = first.at("pos");
    for (size_t i = 0; i < 3; ++i) {
      place.pos[i] = pos.at(i).get<float>();
    }
    place.angleZ = first.value("angleZ", 0.f);
    startPoint = place;
  }
  return std::make_shared<const StableIds>(loadOrder, forgetPlugins,
                                           startPoint);
}

std::shared_ptr<DatabaseFactory::Database> DatabaseFactory::Create(
  nlohmann::json settings, std::shared_ptr<spdlog::logger> logger,
  const std::shared_ptr<const StableIds>& stableIds)
{
  auto databaseDriver = settings.count("databaseDriver")
    ? settings["databaseDriver"].get<std::string>()
    : std::string("file");

  if (databaseDriver == "file") {
    auto databaseName = settings.count("databaseName")
      ? settings["databaseName"].get<std::string>()
      : std::string("world");

    logger->info("Using file with name '" + databaseName + "'");
    return std::make_shared<FileDatabase>(databaseName, logger);
  }

  if (databaseDriver == "mongodb") {
    auto databaseName = settings.count("databaseName")
      ? settings["databaseName"].get<std::string>()
      : std::string("db");

    // databaseUriFile names a file holding the connection string, so a
    // password in it stays out of server-settings.json, which backups and
    // tools copy and read (Thornswood #6237). The file's text is never logged.
    std::string databaseUri;
    if (settings.count("databaseUriFile")) {
      databaseUri =
        ReadUriFile(settings["databaseUriFile"].get<std::string>());
    } else {
      databaseUri = settings.at("databaseUri").get<std::string>();
    }
    logger->info("Using mongodb with name '" + databaseName + "'");
    return std::make_shared<MongoDatabase>(databaseUri, databaseName,
                                           stableIds);
  }

  if (databaseDriver == "zip") {
    auto databaseName = settings.count("databaseName")
      ? settings["databaseName"].get<std::string>()
      : std::string("world");

    logger->info("Using zip with name '" + databaseName + "'");
    return std::make_shared<ZipDatabase>(databaseName, logger);
  }

  throw std::runtime_error("Unrecognized databaseDriver: " + databaseDriver);
}
