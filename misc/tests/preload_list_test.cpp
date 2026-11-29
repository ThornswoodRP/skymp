// Which plugins SkyrimPlatform preloads in SKSE's preload phase (Thornswood
// #7524), on the real file system: <name>.dll with <name>_preload.txt beside
// it, the convention Engine Fixes and SKSE Menu Framework ship for.
// PreloadList.h has no game or Windows types, so this runs the same list the
// game gets.
#include "PreloadList.h"
#include <cstdio>
#include <fstream>
#include <string>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

namespace fs = std::filesystem;

static void Touch(const fs::path& p)
{
  std::ofstream(p).put('\0');
}

int main(int argc, char** argv)
{
  const fs::path root =
    argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "preload-list";
  fs::remove_all(root);
  const fs::path plugins = root / "Data" / "SKSE" / "Plugins";
  fs::create_directories(plugins);

  // What the game folder on One holds (29 Nov): both ask, both are there.
  Touch(plugins / "EngineFixes.dll");
  Touch(plugins / "EngineFixes_preload.txt");
  Touch(plugins / "SKSEMenuFramework.dll");
  Touch(plugins / "SKSEMenuFramework_preload.txt");
  // Plugins that do not ask are not preloaded.
  Touch(plugins / "SkyrimPlatform.dll");
  Touch(plugins / "MpClientPlugin.dll");
  Touch(plugins / "EngineFixes.toml");
  Touch(plugins / "SKSEMenuFramework.ini");
  // Case is ignored in the suffix and the extension, as the d3dx9_42
  // preloader ignores it.
  Touch(plugins / "zeta.dll");
  Touch(plugins / "zeta_PRELOAD.TXT");
  // A request with no DLL beside it names nothing to load.
  Touch(plugins / "Gone_preload.txt");
  // No name before the suffix.
  Touch(plugins / "_preload.txt");
  // Not a .txt, and not ending in _preload.
  Touch(plugins / "Other.dll");
  Touch(plugins / "Other_preload.ini");
  Touch(plugins / "Other_preloaded.txt");
  // A folder is not a request.
  Touch(plugins / "Folder.dll");
  fs::create_directories(plugins / "Folder_preload.txt");

  std::error_code error;
  std::vector<PreloadList::Plugin> found = PreloadList::Find(plugins, error);
  CHECK(!error);
  CHECK(found.size() == 3);
  if (found.size() == 3) {
    // By name, ignoring case.
    CHECK(found[0].name == "EngineFixes");
    CHECK(found[1].name == "SKSEMenuFramework");
    CHECK(found[2].name == "zeta");
    CHECK(found[0].dll == plugins / "EngineFixes.dll");
    CHECK(found[1].dll == plugins / "SKSEMenuFramework.dll");
    CHECK(found[2].dll == plugins / "zeta.dll");
  }

  // The same folder gives the same list.
  std::vector<PreloadList::Plugin> again = PreloadList::Find(plugins, error);
  CHECK(!error);
  CHECK(again.size() == found.size());

  // A folder with no requests gives none.
  const fs::path empty = root / "empty";
  fs::create_directories(empty);
  Touch(empty / "SkyrimPlatform.dll");
  CHECK(PreloadList::Find(empty, error).empty());
  CHECK(!error);

  // A folder that is not there gives none and says so.
  CHECK(PreloadList::Find(root / "missing", error).empty());
  CHECK(static_cast<bool>(error));

  fs::remove_all(root);
  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("preload list: all passed\n");
  return 0;
}
