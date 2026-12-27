#include "BookMenuRefusalApi.h"
#include "BookMenuRefusal.h"
#include "EventsApi.h"
#include "JsUtils.h"
#include "SkyrimPlatform.h"

#include <atomic>

// Thornswood #8872. Why, and where the calls are:
// platform_lib/BookMenuRefusal.h.
namespace {
SKSE::Trampoline g_bookMenuTrampoline("Book menu refusal");
std::atomic_bool g_bookMenuInstalled{ false };

BookMenuRefusal::Refusals& RefusedBooks()
{
  static auto* refusals = new BookMenuRefusal::Refusals;
  return *refusals;
}

// The name the copy carries, when somebody gave it one. A name the game makes
// itself, from a message or a quest, is not one.
std::string CopyName(const RE::ExtraDataList* extraList,
                     RE::TESObjectREFR* ref)
{
  auto* list = const_cast<RE::ExtraDataList*>(extraList);
  if (!list && ref) {
    list = &ref->extraList;
  }
  const auto* text =
    list ? list->GetByType<RE::ExtraTextDisplayData>() : nullptr;
  if (!text || text->displayNameText || text->ownerQuest) {
    return std::string();
  }
  const char* name = text->displayName.c_str();
  return name ? std::string(name) : std::string();
}

void Tell(BookMenuRefusal::Read read)
{
  logger::info("book menu: the game's open of book {:x} was refused, copy "
               "'{}', reference {:x}",
               read.bookId, read.name, read.refId);
  SkyrimPlatform::GetSingleton()->AddUpdateTask(
    [read = std::move(read)](Napi::Env env) {
      auto obj = Napi::Object::New(env);
      obj.Set("bookId", Napi::Number::New(env, read.bookId));
      obj.Set("name", Napi::String::New(env, read.name));
      obj.Set("refId", Napi::Number::New(env, read.refId));
      EventsApi::SendEvent("bookMenuRefused", { obj });
    });
}

// In place of the game's three calls to BookMenu::OpenBookMenu.
void OpenBookMenu(const RE::BSString& description,
                  const RE::ExtraDataList* extraList, RE::TESObjectREFR* ref,
                  RE::TESObjectBOOK* book, const RE::NiPoint3& pos,
                  const RE::NiMatrix3& rot, float scale, bool useDefaultPos)
{
  static REL::Relocation<decltype(OpenBookMenu)> original{ REL::ID(
    BookMenuRefusal::kOpenBookMenuId) };
  BookMenuRefusal::OnOpen(
    RefusedBooks(), book ? book->GetFormID() : 0, ref ? ref->GetFormID() : 0,
    [&] { return CopyName(extraList, ref); },
    [&] {
      original(description, extraList, ref, book, pos, rot, scale,
               useDefaultPos);
    },
    Tell);
}
}

bool BookMenuRefusalApi::Install()
{
  if (g_bookMenuInstalled.load()) {
    return true;
  }
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("book menu: unsupported runtime; no book can be refused");
    return false;
  }
  const auto base = REL::Module::get().base();
  const auto text = REL::Module::get().segment(REL::Segment::textx);
  const auto target =
    REL::ID(BookMenuRefusal::kOpenBookMenuId).address();
  BookMenuRefusal::Ranges openers;
  for (std::size_t i = 0; i < openers.size(); ++i) {
    openers[i] = { REL::ID(BookMenuRefusal::kOpeners[i].id).address(),
                   REL::ID(BookMenuRefusal::kOpeners[i].nextId).address() };
  }
  const auto* code = reinterpret_cast<const std::uint8_t*>(text.address());
  BookMenuRefusal::Sites sites{};
  if (!BookMenuRefusal::FindSites(code, text.size(), text.address(), target,
                                  openers, sites)) {
    logger::error("book menu: the game's opens of a book are not the three "
                  "expected; no book can be refused. Found:");
    for (const auto caller : BookMenuRefusal::FindCallers(
           code, text.size(), text.address(), target)) {
      logger::error("book menu:   {:X}", caller - base);
    }
    return false;
  }
  g_bookMenuTrampoline.create(64);
  for (const auto site : sites) {
    g_bookMenuTrampoline.write_call<5>(site, &OpenBookMenu);
  }
  g_bookMenuInstalled.store(true);
  logger::info("book menu: the game's opens of a book at {:X}, {:X} and {:X} "
               "can be refused",
               sites[0] - base, sites[1] - base, sites[2] - base);
  return true;
}

void BookMenuRefusalApi::Clear()
{
  RefusedBooks().Clear();
}

Napi::Value BookMenuRefusalApi::SetBookMenuRefused(
  const Napi::CallbackInfo& info)
{
  const auto bookId = NapiHelper::ExtractUInt32(info[0], "bookFormId");
  const bool refused = NapiHelper::ExtractBoolean(info[1], "refused");
  if (!g_bookMenuInstalled.load() ||
      !RE::TESForm::LookupByID<RE::TESObjectBOOK>(bookId)) {
    return Napi::Boolean::New(info.Env(), false);
  }
  RefusedBooks().Set(bookId, refused);
  return Napi::Boolean::New(info.Env(), true);
}

void BookMenuRefusalApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("setBookMenuRefused",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(SetBookMenuRefused)));
}
