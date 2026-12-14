// savefile's Writer on the real file system (Thornswood #9064): a save it
// cannot write says why, so LoadGame can name the folder and the reason when
// the game cannot write its starting save. A folder that is not there stands
// for one the game may not open (Controlled Folder Access refuses the open the
// same way), and /dev/full for a full disk: it opens, and every write to it
// fails with "No space left on device". A save it can write leaves no error.
//
//   save_writer_error_test <template.ess> <scratch folder>
#include "savefile/SFReader.h"
#include "savefile/SFWriter.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failed = 0;

void Check(bool value, const std::string& what)
{
  std::cout << (value ? "PASS  " : "FAIL  ") << what << "\n";
  if (!value) {
    ++failed;
  }
}

bool Has(const std::string& text, const std::string& part)
{
  return text.find(part) != std::string::npos;
}

}

int main(int argc, char** argv)
{
  if (argc != 3) {
    std::cerr
      << "usage: save_writer_error_test <template.ess> <scratch folder>\n";
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
  auto save = SaveFile_::Reader(bytes.data(), bytes.size()).GetStructure();
  Check(save != nullptr, "the template reads");
  if (!save) {
    return 1;
  }
  const fs::path scratch = argv[2];
  fs::create_directories(scratch);

  SaveFile_::Writer written(save);
  const fs::path good = scratch / "written.ess";
  Check(written.CreateSaveFile(good), "a save it can write is written");
  Check(written.Error().empty(), "and leaves no error");
  Check(fs::file_size(good) > 0, "and the file has the save in it");

  SaveFile_::Writer refused(save);
  const fs::path missing = scratch / "not-there" / "refused.ess";
  Check(!refused.CreateSaveFile(missing),
        "a save in a folder it cannot open is not written");
  Check(Has(refused.Error(), "could not open it"),
        "and the error says it could not open it: " + refused.Error());
  Check(Has(refused.Error(), "No such file or directory"),
        "with the system's reason");
  Check(!fs::exists(missing), "and nothing is left there");

  if (fs::exists("/dev/full")) {
    SaveFile_::Writer full(save);
    Check(!full.CreateSaveFile("/dev/full"),
          "a save on a full disk is not written");
    Check(Has(full.Error(), "could not write all of it"),
          "and the error says it could not write all of it: " + full.Error());
    Check(Has(full.Error(), "No space left on device"),
          "with the system's reason");
  } else {
    std::cout << "SKIP  the full disk: this system has no /dev/full\n";
  }

  SaveFile_::Writer again(save);
  Check(!again.CreateSaveFile(missing) && again.CreateSaveFile(good) &&
          again.Error().empty(),
        "a writer that failed once and then wrote has no error left");

  std::cout << (failed ? "FAILED" : "PASSED") << "\n";
  return failed ? 1 : 0;
}
