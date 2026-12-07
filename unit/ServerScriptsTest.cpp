#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "MpChangeForms.h"
#include "Quests.h"
#include "database_drivers/FileDatabase.h"
#include "save_storages/AsyncSaveStorage.h"
#include "script_objects/MpFormGameObject.h"
#include "script_storages/CombinedScriptStorage.h"
#include "script_storages/DirectoryScriptStorage.h"
#include "script_storages/IScriptStorage.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// THORNSWOOD (Thornswood #8191, #8192, #8377). The game scripts the server
// never started: a quest's and its aliases' scripts and stage fragments, a
// magic effect's scripts, and the two scripts InitScripts dropped by name
// (CritterSpawn, DA06PreRitualSceneTriggerScript). Each test gives the
// server compiled scripts named as Skyrim.esm's records name them, which
// report what they see to a native the test registers.

extern espm::Loader& GetEspmLoader();

namespace server_scripts_test {

// A Papyrus value in compiled code: None, an identifier (a variable or a
// name), a string or an int.
struct PexValue
{
  uint8_t type = 0;
  std::string text;
  int32_t integer = 0;
};

PexValue Id(const std::string& name)
{
  return { 1, name, 0 };
}

PexValue Str(const std::string& text)
{
  return { 2, text, 0 };
}

struct PexInstruction
{
  uint8_t op = 0;
  std::vector<PexValue> args;
  bool hasVarargs = false;
  std::vector<PexValue> varargs;
};

constexpr uint8_t kOpCallMethod = 0x17;
constexpr uint8_t kOpCallStatic = 0x19;

PexInstruction CallMethod(const std::string& function, const std::string& self,
                          const std::string& result,
                          std::vector<PexValue> args = {})
{
  return { kOpCallMethod, { Id(function), Id(self), Id(result) }, true,
           std::move(args) };
}

PexInstruction CallStatic(const std::string& className,
                          const std::string& function,
                          const std::string& result,
                          std::vector<PexValue> args = {})
{
  return { kOpCallStatic, { Id(className), Id(function), Id(result) }, true,
           std::move(args) };
}

// ThornswoodTestProbe.Hit(tag, value): what a script reports to the test.
PexInstruction Report(const std::string& tag, PexValue value)
{
  return CallStatic("ThornswoodTestProbe", "Hit", "::NoneVar",
                    { Str(tag), std::move(value) });
}

struct PexFunction
{
  std::string name;
  std::vector<std::pair<std::string, std::string>> params;
  std::vector<std::pair<std::string, std::string>> locals;
  std::vector<PexInstruction> code;
};

// Writes a compiled script (.pex, big-endian, as the game's compiler does)
// with one object, no properties and the functions given, all in the empty
// state.
class PexBuilder
{
public:
  PexBuilder(std::string name_, std::string parent_)
    : name(std::move(name_))
    , parent(std::move(parent_))
  {
  }

  PexBuilder& Function(PexFunction function)
  {
    functions.push_back(std::move(function));
    return *this;
  }

  std::vector<uint8_t> Build()
  {
    std::vector<uint8_t> object;
    U16(object, Index(name));
    std::vector<uint8_t> body;
    U16(body, Index(parent));
    U16(body, Index(""));  // docstring
    U32(body, 0);          // user flags
    U16(body, Index(""));  // auto state
    U16(body, 0);          // variables
    U16(body, 0);          // properties
    U16(body, 1);          // states
    U16(body, Index(""));  // the empty state
    U16(body, static_cast<uint16_t>(functions.size()));
    for (auto& function : functions) {
      U16(body, Index(function.name));
      U16(body, Index("None")); // return type
      U16(body, Index(""));     // docstring
      U32(body, 0);             // user flags
      body.push_back(0);        // flags: not native, not global
      U16(body, static_cast<uint16_t>(function.params.size()));
      for (auto& [paramName, paramType] : function.params) {
        U16(body, Index(paramName));
        U16(body, Index(paramType));
      }
      auto locals = function.locals;
      locals.push_back({ "::NoneVar", "None" });
      U16(body, static_cast<uint16_t>(locals.size()));
      for (auto& [localName, localType] : locals) {
        U16(body, Index(localName));
        U16(body, Index(localType));
      }
      U16(body, static_cast<uint16_t>(function.code.size()));
      for (auto& instruction : function.code) {
        body.push_back(instruction.op);
        for (auto& arg : instruction.args) {
          Value(body, arg);
        }
        if (instruction.hasVarargs) {
          Value(body, PexValue{
                        3, "", static_cast<int32_t>(instruction.varargs.size()) });
          for (auto& arg : instruction.varargs) {
            Value(body, arg);
          }
        }
      }
    }
    U32(object, static_cast<uint32_t>(body.size() + 4));
    object.insert(object.end(), body.begin(), body.end());

    std::vector<uint8_t> res;
    U32(res, 0xFA57C0DE);
    res.push_back(3);
    res.push_back(2);
    U16(res, 1);
    U32(res, 0);
    U32(res, 0);
    Text(res, name + ".psc");
    Text(res, "thornswood");
    Text(res, "unit");
    U16(res, static_cast<uint16_t>(strings.size()));
    for (auto& s : strings) {
      Text(res, s);
    }
    res.push_back(1); // debug info: none recorded
    U32(res, 0);
    U32(res, 0);
    U16(res, 0);
    U16(res, 0); // user flags
    U16(res, 1); // objects
    res.insert(res.end(), object.begin(), object.end());
    return res;
  }

private:
  uint16_t Index(const std::string& s)
  {
    for (size_t i = 0; i < strings.size(); ++i) {
      if (strings[i] == s) {
        return static_cast<uint16_t>(i);
      }
    }
    strings.push_back(s);
    return static_cast<uint16_t>(strings.size() - 1);
  }

  static void U16(std::vector<uint8_t>& out, uint16_t v)
  {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
  }

  static void U32(std::vector<uint8_t>& out, uint32_t v)
  {
    U16(out, static_cast<uint16_t>(v >> 16));
    U16(out, static_cast<uint16_t>(v));
  }

  static void Text(std::vector<uint8_t>& out, const std::string& s)
  {
    U16(out, static_cast<uint16_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
  }

  void Value(std::vector<uint8_t>& out, const PexValue& value)
  {
    out.push_back(value.type);
    switch (value.type) {
      case 1:
      case 2:
        U16(out, Index(value.text));
        break;
      case 3:
        U32(out, static_cast<uint32_t>(value.integer));
        break;
      default:
        break;
    }
  }

  std::string name, parent;
  std::vector<PexFunction> functions;
  std::vector<std::string> strings;
};

class MemoryScriptStorage : public IScriptStorage
{
public:
  void Put(const std::string& name, std::vector<uint8_t> pex)
  {
    CIString key(name.data());
    scripts[key] = std::move(pex);
    names.insert(key);
  }

  std::vector<uint8_t> GetScriptPex(const char* scriptName) override
  {
    auto it = scripts.find(CIString(scriptName));
    return it == scripts.end() ? std::vector<uint8_t>() : it->second;
  }

  const std::set<CIString>& ListScripts(bool) override { return names; }

private:
  std::map<CIString, std::vector<uint8_t>> scripts;
  std::set<CIString> names;
};

struct Hit
{
  std::string tag;
  VarValue value;
};

// A server with Skyrim.esm, the test's scripts in front of the unit test
// scripts, and ThornswoodTestProbe.Hit recording what scripts report.
struct Server
{
  std::shared_ptr<PartOne> partOne = std::make_shared<PartOne>();
  std::shared_ptr<std::vector<Hit>> hits =
    std::make_shared<std::vector<Hit>>();

  explicit Server(const std::shared_ptr<MemoryScriptStorage>& scripts)
  {
    partOne->worldState.AttachScriptStorage(
      std::make_shared<CombinedScriptStorage>(
        std::vector<std::shared_ptr<IScriptStorage>>{
          scripts, std::make_shared<DirectoryScriptStorage>(TEST_PEX_DIR) }));
    partOne->AttachEspm(&GetEspmLoader());
    auto recorded = hits;
    partOne->worldState.GetPapyrusVm().RegisterFunction(
      "ThornswoodTestProbe", "Hit", FunctionType::GlobalFunction,
      [recorded](VarValue, std::vector<VarValue> args) {
        recorded->push_back(
          { static_cast<const char*>(args.at(0)), args.at(1) });
        return VarValue::None();
      });
  }

  WorldState& World() { return partOne->worldState; }

  std::vector<VarValue> Reported(const std::string& tag) const
  {
    std::vector<VarValue> res;
    for (auto& hit : *hits) {
      if (hit.tag == tag) {
        res.push_back(hit.value);
      }
    }
    return res;
  }

  MpActor& AddPerson(const MpObjectReference& beside, uint32_t formId)
  {
    World().AddForm(std::make_unique<MpActor>(
                      LocationalData{ beside.GetPos(), NiPoint3(),
                                      beside.GetCellOrWorld() },
                      FormCallbacks::DoNothing()),
                    formId);
    auto& actor = World().GetFormAt<MpActor>(formId);
    actor.RegisterProfileId(42);
    return actor;
  }
};

uint32_t FormIdOf(const VarValue& value)
{
  auto form = GetFormPtr<MpForm>(value);
  return form ? form->GetFormId() : 0;
}

}

TEST_CASE("CritterSpawn and DA06PreRitualSceneTriggerScript run, and "
          "Game.GetPlayer answers the person who loaded them",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("CritterSpawn",
               PexBuilder("CritterSpawn", "ObjectReference")
                 .Function({ "OnLoad",
                             {},
                             { { "player", "Actor" } },
                             { CallStatic("Game", "GetPlayer", "player"),
                               Report("critter player", Id("player")) } })
                 .Build());
  scripts->Put(
    "DA06PreRitualSceneTriggerScript",
    PexBuilder("DA06PreRitualSceneTriggerScript", "ObjectReference")
      .Function({ "OnLoad",
                  {},
                  { { "stage", "Int" },
                    { "atubName", "String" },
                    { "player", "Actor" } },
                  { CallMethod("GetStage", "::DA06_var", "stage"),
                    Report("da06 stage", Id("stage")),
                    CallMethod("GetName", "::Atub_var", "atubName"),
                    Report("atub", Id("atubName")),
                    CallStatic("Game", "GetPlayer", "player"),
                    Report("da06 player", Id("player")) } })
      .Build());
  // The unit test scripts have Alias but not ReferenceAlias, which an
  // alias's natives are found through.
  scripts->Put("ReferenceAlias",
               PexBuilder("ReferenceAlias", "Alias").Build());
  Server server(scripts);

  // A critter spawner in Tamriel, and the DA06 scene trigger near
  // Largashbur: Skyrim.esm's own references.
  auto& critters = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  auto& trigger = server.World().GetFormAt<MpObjectReference>(0xeab2b);

  auto& visitor = server.AddPerson(critters, 0xff000000);
  MpObjectReference::Subscribe(&critters, &visitor);
  REQUIRE(critters.HasScript("CritterSpawn"));
  auto critterPlayer = server.Reported("critter player");
  REQUIRE(critterPlayer.size() == 1);
  REQUIRE(GetFormPtr<MpActor>(critterPlayer[0]) == &visitor);

  auto& other = server.AddPerson(trigger, 0xff000001);
  MpObjectReference::Subscribe(&trigger, &other);
  REQUIRE(trigger.HasScript("DA06PreRitualSceneTriggerScript"));
  // DA06 has not started: its stage is the quest's own, 0.
  REQUIRE(server.Reported("da06 stage").size() == 1);
  REQUIRE(static_cast<int32_t>(server.Reported("da06 stage")[0]) == 0);
  // The Atub property names DA06's alias 0, not the quest.
  REQUIRE(server.Reported("atub").size() == 1);
  REQUIRE(std::string(static_cast<const char*>(
            server.Reported("atub")[0])) == "DA06AtubAlias");
  REQUIRE(GetFormPtr<MpActor>(server.Reported("da06 player").at(0)) ==
          &other);
}

TEST_CASE("A quest that starts with the game starts on the server, with its "
          "alias's scripts and its stage fragment",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();

  // The game's ReferenceAlias, with a function written in Papyrus that a
  // script extending it calls on itself.
  scripts->Put("ReferenceAlias",
               PexBuilder("ReferenceAlias", "Alias")
                 .Function({ "ThornswoodInherited",
                             {},
                             {},
                             { Report("inherited", Id("self")) } })
                 .Build());
  scripts->Put("WhiterunStableScene3Script",
               PexBuilder("WhiterunStableScene3Script", "Quest")
                 .Function({ "OnInit",
                             {},
                             {},
                             { Report("quest init", Id("self")) } })
                 .Build());
  scripts->Put(
    "QF_DialogueWhiterunGuardGateS_000D1984",
    PexBuilder("QF_DialogueWhiterunGuardGateS_000D1984", "Quest")
      .Function({ "Fragment_2",
                  {},
                  { { "stage", "Int" }, { "gate", "ObjectReference" } },
                  { CallMethod("GetStage", "self", "stage"),
                    Report("fragment stage", Id("stage")),
                    CallMethod("GetReference", "::Alias_InteriorGate_var",
                               "gate"),
                    Report("fragment gate", Id("gate")) } })
      .Build());
  scripts->Put(
    "defaultsetstagealiasscript",
    PexBuilder("defaultsetstagealiasscript", "ReferenceAlias")
      .Function({ "OnInit",
                  {},
                  { { "ref", "ObjectReference" } },
                  { CallMethod("GetReference", "self", "ref"),
                    Report("alias init", Id("ref")),
                    Report("alias stage property", Id("::stage_var")),
                    CallMethod("ThornswoodInherited", "self", "::NoneVar") } })
      .Function({ "OnActivate",
                  { { "akActionRef", "ObjectReference" } },
                  {},
                  { Report("alias activate", Id("akActionRef")) } })
      .Build());
  Server server(scripts);

  constexpr uint32_t kGateStop = 0xd1984; // DialogueWhiterunGuardGateStop
  constexpr uint32_t kInteriorGate = 0x1b1f3;

  auto quest = server.World().GetQuests().Get(kGateStop);
  REQUIRE(quest);
  REQUIRE(quest->IsStartGameEnabled());
  REQUIRE_FALSE(quest->IsRunning());

  REQUIRE(quest->Start(nullptr));
  REQUIRE(quest->IsRunning());
  REQUIRE(quest->HasScript("WhiterunStableScene3Script"));

  auto questInit = server.Reported("quest init");
  REQUIRE(questInit.size() == 1);
  REQUIRE(static_cast<IGameObject*>(questInit[0]) == quest.get());

  auto alias = quest->GetAlias(6);
  REQUIRE(alias);
  REQUIRE(alias->GetName() == "InteriorGate");
  REQUIRE(alias->GetFilledId() == kInteriorGate);
  REQUIRE(alias->HasScript("defaultsetstagealiasscript"));
  REQUIRE(FormIdOf(server.Reported("alias init").at(0)) == kInteriorGate);
  REQUIRE(static_cast<int32_t>(
            server.Reported("alias stage property").at(0)) == 10);
  // Found in ReferenceAlias, the script the alias's script extends.
  REQUIRE(static_cast<IGameObject*>(server.Reported("inherited").at(0)) ==
          alias.get());

  // The gate's events reach the alias that holds it.
  auto& gate = server.World().GetFormAt<MpObjectReference>(kInteriorGate);
  auto& person = server.AddPerson(gate, 0xff000000);
  VarValue personValue(person.ToGameObject());
  server.World().SendPapyrusEvent(&gate, "OnActivate", &personValue, 1);
  REQUIRE(GetFormPtr<MpActor>(server.Reported("alias activate").at(0)) ==
          &person);

  // Stage 10 runs its fragment, which sees the stage it runs for.
  REQUIRE(quest->SetStage(10, nullptr));
  REQUIRE(quest->GetCurrentStage() == 10);
  REQUIRE(quest->IsStageDone(10));
  REQUIRE(static_cast<int32_t>(server.Reported("fragment stage").at(0)) ==
          10);
  REQUIRE(FormIdOf(server.Reported("fragment gate").at(0)) == kInteriorGate);
  // A stage that is done is not set again: the quest does not repeat
  // stages.
  REQUIRE_FALSE(quest->SetStage(10, nullptr));
  REQUIRE(server.Reported("fragment stage").size() == 1);
  // A stage the quest doesn't have is not set.
  REQUIRE_FALSE(quest->SetStage(55, nullptr));

  quest->Stop();
  REQUIRE_FALSE(quest->IsRunning());
  REQUIRE(alias->GetFilledId() == 0);
  REQUIRE(server.World().GetQuests().AliasesHolding(kInteriorGate).empty());
}

TEST_CASE("The quests that start with the game start with the world, but "
          "not one with a required alias the server can't fill",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());

  server.World().GetQuests().StartQuests();
  // DialogueWhiterunGuardGateStop starts with the game, its one alias
  // forced to a gate.
  REQUIRE(server.World().GetQuests().Get(0xd1984)->IsRunning());

  // DA06's DA06ShagrolHammerAlias is filled by creating an object.
  auto da06 = server.World().GetQuests().Get(0x3b681);
  REQUIRE(da06);
  REQUIRE_FALSE(da06->Start(nullptr));
  REQUIRE_FALSE(da06->IsRunning());
  REQUIRE(da06->GetAlias(0)->GetFilledId() == 0);
  REQUIRE_FALSE(da06->SetStage(10, nullptr));

  // Not a quest.
  REQUIRE_FALSE(server.World().GetQuests().Get(0x77d2f));
}

namespace server_scripts_test {

// A save storage on a folder of its own, as the server's world folder is.
struct WorldFolder
{
  std::filesystem::path root = std::filesystem::temp_directory_path() /
    ("thornswood-quests-" +
     std::to_string(
       std::chrono::steady_clock::now().time_since_epoch().count()));

  ~WorldFolder() { std::filesystem::remove_all(root); }

  std::shared_ptr<
    Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
  Open() const
  {
    return std::make_shared<
      Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>(
      std::make_shared<FileDatabase>(root.string(), spdlog::default_logger()),
      spdlog::default_logger(), "file");
  }
};

// Stops the server's world the way the server stops: every save it accepted
// is written before it goes.
void StopWorld(PartOne& partOne)
{
  const auto result = partOne.worldState.CompleteSavesForShutdown(10000);
  REQUIRE(result.phase ==
          WorldState::SaveCompletionResult::Phase::WritesCompleted);
}

// Whether one of this quest's aliases holds the form.
bool HeldBy(Server& server, uint32_t formId, const QuestGameObject& quest)
{
  for (auto& alias : server.World().GetQuests().AliasesHolding(formId)) {
    if (alias->GetQuest() == &quest) {
      return true;
    }
  }
  return false;
}

// How many times this quest's own script reported its OnInit.
size_t InitsOf(const Server& server, QuestGameObject& quest)
{
  size_t n = 0;
  for (auto& value : server.Reported("quest init")) {
    if (static_cast<IGameObject*>(value) == &quest) {
      ++n;
    }
  }
  return n;
}

std::shared_ptr<MemoryScriptStorage> GateStopScripts()
{
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("ReferenceAlias", PexBuilder("ReferenceAlias", "Alias").Build());
  scripts->Put("WhiterunStableScene3Script",
               PexBuilder("WhiterunStableScene3Script", "Quest")
                 .Function({ "OnInit",
                             {},
                             {},
                             { Report("quest init", Id("self")) } })
                 .Build());
  scripts->Put(
    "QF_DialogueWhiterunGuardGateS_000D1984",
    PexBuilder("QF_DialogueWhiterunGuardGateS_000D1984", "Quest")
      .Function({ "Fragment_2",
                  {},
                  { { "stage", "Int" } },
                  { CallMethod("GetStage", "self", "stage"),
                    Report("fragment stage", Id("stage")) } })
      .Build());
  scripts->Put(
    "defaultsetstagealiasscript",
    PexBuilder("defaultsetstagealiasscript", "ReferenceAlias")
      .Function({ "OnInit",
                  {},
                  { { "ref", "ObjectReference" } },
                  { CallMethod("GetReference", "self", "ref"),
                    Report("alias init", Id("ref")) } })
      .Build());
  return scripts;
}

}

TEST_CASE("A quest's state on the server survives a restart",
          "[Papyrus][espm][save]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kGateStop = 0xd1984; // DialogueWhiterunGuardGateStop
  constexpr uint32_t kInteriorGate = 0x1b1f3;
  constexpr uint32_t kCritterSpawner = 0x77d2f;
  WorldFolder folder;

  // Before the restart: the quest runs, is at stage 10, and a script has
  // moved its InteriorGate alias from the gate to a critter spawner.
  {
    Server server(GateStopScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->Start(nullptr));
    REQUIRE(quest->SetStage(10, nullptr));
    REQUIRE(server.Reported("fragment stage").size() == 1);
    quest->GetAlias(6)->ForceTo(kCritterSpawner);
    StopWorld(*server.partOne);
  }

  // After it: the quest is running at stage 10 with what was in its alias,
  // its scripts are new and get OnInit, and stage 10's fragment, which ran
  // before the restart, does not run again.
  {
    Server server(GateStopScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    server.World().GetQuests().StartQuests();

    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->IsRunning());
    REQUIRE(quest->GetCurrentStage() == 10);
    REQUIRE(quest->IsStageDone(10));
    REQUIRE(quest->HasScript("WhiterunStableScene3Script"));
    REQUIRE(quest->GetAlias(6)->GetFilledId() == kCritterSpawner);
    REQUIRE(HeldBy(server, kCritterSpawner, *quest));
    REQUIRE_FALSE(HeldBy(server, kInteriorGate, *quest));
    // Other quests that start with the game start beside it, some with
    // the same scripts, so what each script reports is told apart by who
    // reported it.
    REQUIRE(InitsOf(server, *quest) == 1);
    auto aliasInits = server.Reported("alias init");
    REQUIRE(std::count_if(aliasInits.begin(), aliasInits.end(), [&](auto& v) {
              return FormIdOf(v) == kCritterSpawner;
            }) == 1);
    REQUIRE(server.Reported("fragment stage").empty());
    REQUIRE_FALSE(quest->SetStage(10, nullptr));

    // Stopped now, by a script.
    quest->Stop();
    StopWorld(*server.partOne);
  }

  // A quest that starts with the game and was stopped stays stopped, with
  // the stages it had done.
  {
    Server server(GateStopScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    server.World().GetQuests().StartQuests();

    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->IsStartGameEnabled());
    REQUIRE_FALSE(quest->IsRunning());
    REQUIRE(quest->IsStageDone(10));
    REQUIRE(quest->GetAlias(6)->GetFilledId() == 0);
    REQUIRE_FALSE(HeldBy(server, kInteriorGate, *quest));
    REQUIRE(InitsOf(server, *quest) == 0);
  }
}

TEST_CASE("A quest's state is written and read back whole", "[save]")
{
  MpChangeForm saved;
  saved.recType = MpChangeForm::QUST;
  saved.formDesc = FormDesc(0xd1984, "Skyrim.esm");
  saved.baseDesc = saved.formDesc;
  QuestState state;
  state.running = true;
  state.completed = true;
  state.currentStage = 20;
  state.stagesDone = { 10, 20 };
  state.aliasFills = { { 6, FormDesc(0x77d2f, "Skyrim.esm") },
                       { 7, FormDesc(0x1a, "") } };
  saved.quest = state;

  auto json = MpChangeForm::ToJson(saved).dump();
  simdjson::dom::parser parser;
  auto element = parser.parse(json).value();
  auto read = MpChangeForm::JsonToChangeForm(element);
  REQUIRE(read.recType == MpChangeForm::QUST);
  REQUIRE(read.quest == saved.quest);
  REQUIRE(read.formDesc == saved.formDesc);
  REQUIRE(read == saved);

  // A reference's change form has no quest state.
  MpChangeForm reference;
  reference.formDesc = FormDesc(0x77d2f, "Skyrim.esm");
  json = MpChangeForm::ToJson(reference).dump();
  REQUIRE(nlohmann::json::parse(json).count("quest") == 0);
  element = parser.parse(json).value();
  REQUIRE_FALSE(MpChangeForm::JsonToChangeForm(element).quest.has_value());
}

TEST_CASE("A magic effect's own script starts and finishes with the effect",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "MagicImodOnPlayerHitScript",
    PexBuilder("MagicImodOnPlayerHitScript", "ActiveMagicEffect")
      .Function({ "OnEffectStart",
                  { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
                  { { "base", "MagicEffect" } },
                  { Report("effect start", Id("akTarget")),
                    CallMethod("GetBaseObject", "self", "base"),
                    Report("effect base", Id("base")) } })
      .Function({ "OnEffectFinish",
                  { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
                  {},
                  { Report("effect finish", Id("akCaster")) } })
      .Build());
  Server server(scripts);

  auto& anchor = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  auto& drinker = server.AddPerson(anchor, 0xff000000);

  // AlchDamageHealth, which DamageHealth01 and the brews of it carry.
  constexpr uint32_t kAlchDamageHealth = 0x3eb42;
  std::vector<espm::Effects::Effect> effects(1);
  effects[0].effectId = kAlchDamageHealth;
  effects[0].magnitude = 1.f;
  effects[0].duration = 0;
  drinker.ApplyMagicEffects(effects);

  REQUIRE(GetFormPtr<MpActor>(server.Reported("effect start").at(0)) ==
          &drinker);
  auto base = GetRecordPtr(server.Reported("effect base").at(0));
  REQUIRE(base.rec);
  REQUIRE(base.ToGlobalId(base.rec->GetId()) == kAlchDamageHealth);
  // No duration: it finishes as soon as it starts.
  REQUIRE(GetFormPtr<MpActor>(server.Reported("effect finish").at(0)) ==
          &drinker);
  auto& effectScripts = server.World().GetMagicEffectScripts();
  REQUIRE(effectScripts.EffectsOn(drinker.GetFormId()).empty());

  // With a duration it lasts until it is dispelled or its time is up.
  effects[0].duration = 30;
  drinker.ApplyMagicEffects(effects);
  REQUIRE(server.Reported("effect start").size() == 2);
  auto lasting = effectScripts.EffectsOn(drinker.GetFormId());
  REQUIRE(lasting.size() == 1);
  REQUIRE(server.Reported("effect finish").size() == 1);
  effectScripts.Finish(lasting[0]);
  REQUIRE(server.Reported("effect finish").size() == 2);
  REQUIRE(effectScripts.EffectsOn(drinker.GetFormId()).empty());

  // THORNSWOOD (Thornswood #8379). The script machine let go of the finished
  // effect, so it is freed with its scripts once the test drops it.
  std::weak_ptr<ActiveMagicEffectGameObject> finished = lasting[0];
  lasting.clear();
  REQUIRE(finished.expired());
}
