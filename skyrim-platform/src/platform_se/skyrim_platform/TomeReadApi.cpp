#include "TomeReadApi.h"
#include "EventsApi.h"
#include "SkyrimPlatform.h"
#include "TomeRead.h"

#include <atomic>

// Thornswood #4618. Why, and what is replaced: platform_lib/TomeRead.h.
namespace {
SKSE::Trampoline g_tomeReadTrampoline("Tome read");
std::atomic_bool g_tomeReadInstalled{ false };
std::atomic_bool g_tomeReadsAsked{ false };

void Ask(std::uint32_t bookId)
{
  logger::info("tome read: asking the server about {:x}", bookId);
  SkyrimPlatform::GetSingleton()->AddUpdateTask([bookId](Napi::Env env) {
    auto obj = Napi::Object::New(env);
    obj.Set("bookId", Napi::Number::New(env, bookId));
    EventsApi::SendEvent("tomeRead", { obj });
  });
}

// In place of the game's calls of TESObjectBOOK::Read.
bool ReadBook(RE::TESObjectBOOK* book, RE::TESObjectREFR* reader)
{
  static REL::Relocation<decltype(ReadBook)> original{ REL::ID(
    TomeRead::kReadId) };
  TomeRead::Book read;
  if (book) {
    read.id = book->GetFormID();
    read.teachesSpell = book->TeachesSpell();
  }
  return TomeRead::OnRead(
    g_tomeReadsAsked.load(),
    reader && reader == RE::PlayerCharacter::GetSingleton(), read,
    [&] { return original(book, reader); }, Ask);
}
}

bool TomeReadApi::Install()
{
  if (g_tomeReadInstalled.load()) {
    return true;
  }
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("tome read: unsupported runtime; the game reads tomes");
    return false;
  }
  const auto base = REL::Module::get().base();
  const auto text = REL::Module::get().segment(REL::Segment::textx);
  const auto read = REL::ID(TomeRead::kReadId).address();
  const auto readEnd = REL::ID(TomeRead::kNextId).address();
  if (readEnd <= read ||
      !TomeRead::IsRead(reinterpret_cast<const std::uint8_t*>(read),
                        readEnd - read, read,
                        REL::ID(TomeRead::kAddSpellId).address())) {
    logger::error("tome read: the function at {:X} is not the read expected; "
                  "the game reads tomes",
                  read - base);
    return false;
  }
  std::vector<std::uintptr_t> sites;
  const bool found =
    TomeRead::FindSites(reinterpret_cast<const std::uint8_t*>(text.address()),
                        text.size(), text.address(), read, sites);
  for (const auto site : sites) {
    logger::info("tome read: the game reads a book at {:X}", site - base);
  }
  if (!found) {
    logger::error("tome read: {} calls of the read are not what was "
                  "expected; the game reads tomes",
                  sites.size());
    return false;
  }
  g_tomeReadTrampoline.create(16 * sites.size());
  for (const auto site : sites) {
    g_tomeReadTrampoline.write_call<5>(site, &ReadBook);
  }
  g_tomeReadInstalled.store(true);
  logger::info("tome read: the server can be asked about a tome first");
  return true;
}

void TomeReadApi::Clear()
{
  g_tomeReadsAsked.store(false);
}

Napi::Value TomeReadApi::SetTomeReadsAsked(const Napi::CallbackInfo& info)
{
  const bool asked = NapiHelper::ExtractBoolean(info[0], "asked");
  if (!g_tomeReadInstalled.load()) {
    return Napi::Boolean::New(info.Env(), false);
  }
  g_tomeReadsAsked.store(asked);
  return Napi::Boolean::New(info.Env(), true);
}

void TomeReadApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("setTomeReadsAsked",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(SetTomeReadsAsked)));
}
