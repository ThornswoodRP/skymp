#pragma once
// Which SKSE plugins ask to be loaded before the game's global initializers
// (Thornswood #7524). A plugin asks by shipping <name>_preload.txt beside
// <name>.dll in Data\SKSE\Plugins; Engine Fixes and SKSE Menu Framework both
// do. The file's contents are never read, only its name, the same convention
// the d3dx9_42.dll plugin preloader reads. No game or Windows types, so
// misc/tests/preload_list_test.cpp runs the same list the game gets.
#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace PreloadList {

// UTF-8 for the log and for comparing names; path::string() throws on a
// name the ANSI code page cannot hold, u8string() never does.
inline std::string Utf8(const std::filesystem::path& p)
{
  auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

// ASCII letters only, so a UTF-8 name keeps its other bytes.
inline std::string Lower(std::string s)
{
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return s;
}

struct Plugin
{
  std::string name;          // the base name, UTF-8: "EngineFixes"
  std::filesystem::path dll; // pluginsDir / "EngineFixes.dll"
};

// The plugins in pluginsDir that ask to be preloaded and whose DLL is there,
// in the order they are loaded: by name, ignoring case, so the same folder
// always loads in the same order. A _preload.txt with no DLL beside it names
// nothing to load and is left out. A folder that cannot be read gives an
// empty list and sets error.
inline std::vector<Plugin> Find(const std::filesystem::path& pluginsDir,
                                std::error_code& error)
{
  std::vector<Plugin> found;
  error.clear();
  std::filesystem::directory_iterator it(pluginsDir, error);
  if (error) {
    return found;
  }
  // "_preload" is ASCII, so it is the same count of characters in the
  // native string (wide on Windows) as in UTF-8.
  const std::string suffix = "_preload";
  for (const std::filesystem::directory_iterator end; it != end;
       it.increment(error)) {
    if (error) {
      found.clear();
      return found;
    }
    std::error_code fileError;
    if (!it->is_regular_file(fileError) || fileError) {
      continue;
    }
    const std::filesystem::path& file = it->path();
    if (Lower(Utf8(file.extension())) != ".txt") {
      continue;
    }
    const std::filesystem::path stem = file.stem();
    const std::string stem8 = Utf8(stem);
    if (stem8.size() <= suffix.size() ||
        Lower(stem8.substr(stem8.size() - suffix.size())) != suffix) {
      continue;
    }
    const auto& native = stem.native();
    std::filesystem::path dllName(
      native.substr(0, native.size() - suffix.size()));
    const std::string name = Utf8(dllName);
    dllName += ".dll";
    const std::filesystem::path dll = pluginsDir / dllName;
    std::error_code dllError;
    if (!std::filesystem::is_regular_file(dll, dllError) || dllError) {
      continue;
    }
    found.push_back({ name, dll });
  }
  std::sort(found.begin(), found.end(), [](const Plugin& a, const Plugin& b) {
    return Lower(a.name) < Lower(b.name);
  });
  return found;
}

}
