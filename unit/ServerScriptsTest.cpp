#include "MerchantTransferController.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "GameClock.h"
#include "GlobalVariables.h"
#include "HitMessage.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "MpChangeForms.h"
#include "PerkEntryPoints.h"
#include "Quests.h"
#include "SpellCastMessage.h"
#include "database_drivers/FileDatabase.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/QUST.h"
#include "save_storages/AsyncSaveStorage.h"
#include "script_objects/MpFormGameObject.h"
#include "script_storages/CombinedScriptStorage.h"
#include "script_storages/DirectoryScriptStorage.h"
#include "script_storages/IScriptStorage.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <spdlog/sinks/ostream_sink.h>
#include <sstream>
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

PexValue Int(int32_t value)
{
  return { 3, "", value };
}

struct PexInstruction
{
  uint8_t op = 0;
  std::vector<PexValue> args;
  bool hasVarargs = false;
  std::vector<PexValue> varargs;
};

constexpr uint8_t kOpAssign = 0x0d;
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

// variable = value
PexInstruction Assign(const std::string& variable, PexValue value)
{
  return { kOpAssign, { Id(variable), std::move(value) }, false, {} };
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
// with one object, no properties, the variables given (each starting at its
// type's empty value) and the functions given, all in the empty state.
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

  PexBuilder& Variable(std::string variableName, std::string typeName)
  {
    variables.push_back({ std::move(variableName), std::move(typeName) });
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
    U16(body, static_cast<uint16_t>(variables.size()));
    for (auto& [variableName, typeName] : variables) {
      U16(body, Index(variableName));
      U16(body, Index(typeName));
      U32(body, 0);       // user flags
      body.push_back(0);  // no value: the type's empty value
    }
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
  std::vector<std::pair<std::string, std::string>> variables;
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

  // TG00's TG00PlayerAlias is forced to the player, whom the server has
  // not (Thornswood #8191).
  auto tg00 = server.World().GetQuests().Get(0x21556);
  REQUIRE(tg00);
  REQUIRE(tg00->IsStartGameEnabled());
  REQUIRE_FALSE(tg00->Start(nullptr));
  REQUIRE_FALSE(tg00->IsRunning());
  for (auto& alias : tg00->GetAliases()) {
    REQUIRE(alias->GetFilledId() == 0);
  }
  REQUIRE_FALSE(tg00->SetStage(10, nullptr));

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
// is written before it goes, within the server's own limit, kSaveTimeoutMs in
// skymp5-server/ts/serverStop.ts (Thornswood #9095). Restarting every quest
// that starts with the game leaves 431 change forms to write, each flushed
// and moved into place on its own: 3.7 s on a quiet Windows runner, over the
// 10 s this once gave when the unit tests share the runner's disk.
void StopWorld(PartOne& partOne)
{
  const auto result = partOne.worldState.CompleteSavesForShutdown(25000);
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

// THORNSWOOD (Thornswood #8375). The alias fills the game has beside a
// forced reference, a unique actor and a forced location, on quests that
// start with the game. Before them, each of these quests did not start.
TEST_CASE("Quest aliases are filled from a location's references, by their "
          "conditions and from another alias's location",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  // The world's NPCs, as the servers run with them: an alias's conditions
  // on an actor (MS14's Innkeeper is in a faction) are answered by the
  // actor the server has.
  server.World().npcEnabled = true;
  server.World().npcAllowEssential = true;
  server.World().npcAllowCrimeFaction = true;
  auto& quests = server.World().GetQuests();
  quests.StartQuests();

  // CW: location alias 9 is SolitudeBluePalaceLocation, and alias 10 is its
  // reference of the location ref type 0x1bdf1, a marker in
  // SolitudeJusticiarsHeadquarters; the same for Windhelm in 11 and 12.
  auto cw = quests.Get(0x19e53);
  REQUIRE(cw->IsRunning());
  REQUIRE(cw->GetAlias(9)->GetFilledId() == 0x20086);
  REQUIRE(cw->GetAlias(10)->GetFilledId() == 0x72142);
  REQUIRE(cw->GetAlias(11)->GetFilledId() == 0x209f2);
  REQUIRE(cw->GetAlias(12)->GetFilledId() == 0x209dc);

  // CWObj: alias 5 is location alias 26's (MilitaryCampRiftImperialLocation)
  // reference of the type 0x205cc, by the reference's own XLRT.
  auto cwObj = quests.Get(0x29940);
  REQUIRE(cwObj->IsRunning());
  REQUIRE(cwObj->GetAlias(26)->GetFilledId() == 0x1926e);
  REQUIRE(cwObj->GetAlias(5)->GetFilledId() == 0x38045);

  // MS14's Innkeeper is the one reference its conditions hold for: Jonna.
  auto ms14 = quests.Get(0x25f3e);
  REQUIRE(ms14->IsRunning());
  REQUIRE(ms14->GetAlias(8)->GetFilledId() == 0x1aa62);

  // MGR21's Book is created in alias 5's reference, MGHoldingChestRef,
  // drawn from the leveled list MGR21BookList: an item that is its own
  // reference (Thornswood #8404), out of the world, in the chest.
  constexpr uint32_t kHoldingChest = 0xd762e;
  auto mgr21 = quests.Get(0xe0e04);
  REQUIRE(mgr21->IsRunning());
  REQUIRE(mgr21->GetAlias(5)->GetFilledId() == kHoldingChest);
  const uint32_t book = mgr21->GetAlias(4)->GetFilledId();
  REQUIRE(book >= 0xff000000);
  auto& world = server.World();
  auto& bookRef = world.GetFormAt<MpObjectReference>(book);
  REQUIRE(bookRef.IsDisabled());
  REQUIRE(bookRef.GetBaseType() == "BOOK");
  auto& chest = world.GetFormAt<MpObjectReference>(kHoldingChest);
  // Other start-game quests create their items in the same chest, so the
  // book is one of the chest's references.
  const auto holds = [](const MpObjectReference& holder, uint32_t ref) {
    const auto refs = holder.GetInventory().References();
    return std::find(refs.begin(), refs.end(), ref) != refs.end();
  };
  REQUIRE(holds(chest, book));
  REQUIRE(world.GetItemHolder(book) == kHoldingChest);
  REQUIRE(quests.AliasesHolding(book).size() == 1);
  const uint32_t bookBase = bookRef.GetBaseId();

  // Taken from the chest, it is in the person's pack as itself.
  auto& person = server.AddPerson(chest, 0xff0ffff0);
  auto inChest = std::find_if(
    chest.GetInventory().entries.begin(), chest.GetInventory().entries.end(),
    [&](const Inventory::Entry& entry) { return entry.reference == book; });
  REQUIRE(inChest != chest.GetInventory().entries.end());
  chest.RemoveItems({ Inventory::Entry(*inChest) }, &person);
  REQUIRE_FALSE(holds(chest, book));
  REQUIRE(person.GetInventory().References() ==
          std::vector<uint32_t>{ book });
  REQUIRE(world.GetItemHolder(book) == person.GetFormId());

  // The Book alias is a Quest Object (Thornswood #8424): it is not dropped.
  REQUIRE(quests.IsQuestObject(book));
  auto heldBook = std::find_if(
    person.GetInventory().entries.begin(), person.GetInventory().entries.end(),
    [&](const Inventory::Entry& entry) { return entry.reference == book; });
  REQUIRE(heldBook != person.GetInventory().entries.end());
  REQUIRE_THROWS_AS(person.DropItem(bookBase, Inventory::Entry(*heldBook)),
                    std::runtime_error);
  REQUIRE(person.GetInventory().References() ==
          std::vector<uint32_t>{ book });
  REQUIRE(bookRef.IsDisabled());
  REQUIRE(world.GetItemHolder(book) == person.GetFormId());

  // Nor sold to a merchant. The merchant is made from Hulda's base record:
  // an actor's default base 0x7 is a person, whom the server never runs.
  auto hulda = world.LookupFormById(0x1a66e);
  REQUIRE(hulda);
  REQUIRE(hulda->AsActor());
  world.AddForm(std::make_unique<MpActor>(
                  LocationalData{ chest.GetPos(), NiPoint3(),
                                  chest.GetCellOrWorld() },
                  FormCallbacks::DoNothing(), hulda->AsActor()->GetBaseId()),
                0xff0ffff1);
  auto& merchant = world.GetFormAt<MpActor>(0xff0ffff1);
  merchant.SetServerControlled(true);
  merchant.AddItem(0xf, 100);
  Inventory soldBook;
  soldBook.AddItem(bookBase, 1);
  Inventory price;
  price.AddItem(0xf, 5);
  auto sale = world.GetMerchantTransfers().Begin(
    person, merchant, soldBook, price,
    person.GetInventory().WithoutReferences(),
    person.GetInventoryReceiptDump(), 1);
  REQUIRE_FALSE(sale.ok);
  REQUIRE(sale.reason == "a quest object is not sold");
  REQUIRE(person.GetInventory().References() ==
          std::vector<uint32_t>{ book });

  // DarkBrotherhood's PoisonAlias (alias 48) is created in alias 49's
  // DB03BarrellRef and is no quest object: it is dropped, picked up and
  // used up as an item, as itself.
  constexpr uint32_t kBarrel = 0x97f79;
  auto brotherhood = quests.Get(0x1ea5c);
  REQUIRE(brotherhood->IsRunning());
  REQUIRE(brotherhood->GetAlias(49)->GetFilledId() == kBarrel);
  const uint32_t poison = brotherhood->GetAlias(48)->GetFilledId();
  REQUIRE(poison >= 0xff000000);
  REQUIRE_FALSE(quests.IsQuestObject(poison));
  auto& poisonRef = world.GetFormAt<MpObjectReference>(poison);
  const uint32_t poisonBase = poisonRef.GetBaseId();
  auto& barrel = world.GetFormAt<MpObjectReference>(kBarrel);
  REQUIRE(world.GetItemHolder(poison) == kBarrel);
  auto inBarrel = std::find_if(
    barrel.GetInventory().entries.begin(),
    barrel.GetInventory().entries.end(),
    [&](const Inventory::Entry& entry) { return entry.reference == poison; });
  REQUIRE(inBarrel != barrel.GetInventory().entries.end());
  barrel.RemoveItems({ Inventory::Entry(*inBarrel) }, &person);
  REQUIRE(world.GetItemHolder(poison) == person.GetFormId());

  // Dropped, the reference is back in the world where the person stands.
  auto heldPoison = std::find_if(
    person.GetInventory().entries.begin(), person.GetInventory().entries.end(),
    [&](const Inventory::Entry& entry) { return entry.reference == poison; });
  REQUIRE(heldPoison != person.GetInventory().entries.end());
  REQUIRE(person.DropItem(poisonBase, Inventory::Entry(*heldPoison)));
  REQUIRE(person.GetInventory().References() ==
          std::vector<uint32_t>{ book });
  REQUIRE_FALSE(poisonRef.IsDisabled());
  REQUIRE(world.GetItemHolder(poison) == 0);
  REQUIRE(poisonRef.GetPickupExtra());
  REQUIRE(poisonRef.GetPickupExtra()->reference == poison);

  // Picked up, it leaves the world and is in the pack again.
  poisonRef.Activate(person);
  REQUIRE(poisonRef.IsDisabled());
  REQUIRE_FALSE(poisonRef.IsDeleted());
  REQUIRE(world.GetItemHolder(poison) == person.GetFormId());

  // Used up (taken to nowhere), it is deleted, as the game deletes it.
  person.RemoveItems({ Inventory::Entry(poisonBase, 1) });
  REQUIRE(poisonRef.IsDeleted());
  REQUIRE_FALSE(world.GetItemHolder(poison));
  REQUIRE(person.GetInventory().References() ==
          std::vector<uint32_t>{ book });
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

// THORNSWOOD (Thornswood #8376). Setting a quest stage runs the fragment of
// every log entry whose conditions hold, in the record's order, as the game
// does; the server ran the first entry's fragment only.
namespace server_scripts_test {

// A quest's fragment script whose named fragments report their own names.
std::shared_ptr<MemoryScriptStorage> FragmentsReportingNames(
  const std::string& scriptName, const std::vector<std::string>& fragments)
{
  auto scripts = std::make_shared<MemoryScriptStorage>();
  PexBuilder pex(scriptName, "Quest");
  for (auto& fragment : fragments) {
    pex.Function({ fragment, {}, {}, { Report("fragment", Str(fragment)) } });
  }
  scripts->Put(scriptName, pex.Build());
  return scripts;
}

std::vector<std::string> FragmentsRun(const Server& server)
{
  std::vector<std::string> res;
  for (auto& value : server.Reported("fragment")) {
    res.push_back(static_cast<const char*>(value));
  }
  return res;
}

// A condition as a plugin writes it, run on the subject.
espm::ConditionRecord LogCondition(uint16_t function, uint8_t typeByte,
                                float comparison, uint32_t firstParameter,
                                uint32_t secondParameter = 0)
{
  espm::ConditionRecord condition{};
  condition.ctda.operatorFlag = typeByte;
  condition.ctda.comparisonValue = comparison;
  condition.ctda.functionIndex = function;
  std::memcpy(condition.ctda.functionData, &firstParameter, 4);
  std::memcpy(condition.ctda.functionData + 4, &secondParameter, 4);
  condition.ctda.runOnType = espm::CTDA::RunOnTypeFlags::Subject;
  condition.ctda.unknown2 = -1;
  return condition;
}

espm::ConditionRecord Ored(espm::ConditionRecord condition)
{
  condition.ctda.operatorFlag |= 0x01;
  return condition;
}

}

TEST_CASE("A quest stage runs the fragment of every log entry whose "
          "conditions hold",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  // MQ205 stage 50: entry 0 has no conditions, entry 1 holds once stage 40
  // is done and entry 2 once stage 45 is done.
  constexpr uint32_t kMq205 = 0x2d516;
  Server server(FragmentsReportingNames(
    "QF_MQ205_0002D516",
    { "Fragment_6", "Fragment_19", "Fragment_8", "Fragment_23",
      "Fragment_22" }));
  auto quest = server.World().GetQuests().Get(kMq205);
  REQUIRE(quest);

  using Names = std::vector<std::string>;
  SECTION("Neither")
  {
    REQUIRE(quest->SetStage(50, nullptr));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_8" });
  }
  SECTION("Stage 40 was done")
  {
    REQUIRE(quest->SetStage(40, nullptr));
    REQUIRE(quest->SetStage(50, nullptr));
    REQUIRE(FragmentsRun(server) ==
            Names{ "Fragment_6", "Fragment_8", "Fragment_23" });
  }
  SECTION("Stage 45 was done")
  {
    REQUIRE(quest->SetStage(45, nullptr));
    REQUIRE(quest->SetStage(50, nullptr));
    REQUIRE(FragmentsRun(server) ==
            Names{ "Fragment_19", "Fragment_8", "Fragment_22" });
  }
  SECTION("Both were done")
  {
    REQUIRE(quest->SetStage(40, nullptr));
    REQUIRE(quest->SetStage(45, nullptr));
    REQUIRE(quest->SetStage(50, nullptr));
    REQUIRE(FragmentsRun(server) ==
            Names{ "Fragment_6", "Fragment_19", "Fragment_8", "Fragment_23",
                   "Fragment_22" });
  }
}

TEST_CASE("A quest stage's log entry can ask a global variable, which "
          "scripts read and set",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  // DA08 stage 60: entry 0 holds when TRUEGlobal is 1, entry 1 when it is
  // 0; either completes the quest. Stage 0 is its start-up stage.
  constexpr uint32_t kDa08 = 0x4a37b;
  constexpr uint32_t kTrueGlobal = 0x216a9;
  Server server(FragmentsReportingNames(
    "QF_DA08_0004A37B", { "Fragment_16", "Fragment_22", "Fragment_35" }));
  auto quest = server.World().GetQuests().Get(kDa08);
  REQUIRE(quest);

  using Names = std::vector<std::string>;
  SECTION("As the plugin sets it")
  {
    REQUIRE(server.World().GetGlobalVariables().Get(kTrueGlobal) == 1.f);
    REQUIRE(quest->SetStage(60, nullptr));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_16", "Fragment_22" });
    REQUIRE(quest->IsCompleted());
  }
  SECTION("Set by a script")
  {
    auto& vm = server.World().GetPapyrusVm();
    std::vector<VarValue> formId{ VarValue(
      static_cast<int32_t>(kTrueGlobal)) };
    auto global = vm.CallStatic("Game", "GetFormEx", formId);
    auto globalObject = static_cast<IGameObject*>(global);
    REQUIRE(globalObject);
    std::vector<VarValue> none;
    REQUIRE(static_cast<double>(
              vm.CallMethod(globalObject, "GetValue", none)) == 1.0);
    std::vector<VarValue> zero{ VarValue(0.0) };
    vm.CallMethod(globalObject, "SetValue", zero);
    REQUIRE(static_cast<double>(
              vm.CallMethod(globalObject, "GetValue", none)) == 0.0);
    REQUIRE(server.World().GetGlobalVariables().Get(kTrueGlobal) == 0.f);

    REQUIRE(quest->SetStage(60, nullptr));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_16", "Fragment_35" });
    REQUIRE(quest->IsCompleted());
  }
  // Not a global.
  REQUIRE_FALSE(server.World().GetGlobalVariables().Get(kDa08));
  REQUIRE_FALSE(server.World().GetGlobalVariables().Set(kDa08, 1.f));
}

// Thornswood #8449: the calendar globals are the server's game clock, the
// same date, hour and days the clients' TimeService sets, and a script does
// not move them.
TEST_CASE("The calendar globals read the game clock", "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(FragmentsReportingNames("QF_DA08_0004A37B", {}));
  auto& globals = server.World().GetGlobalVariables();

  auto before = GameClock::Now();
  auto daysPassed = globals.Get(GameClock::kGameDaysPassed);
  auto year = globals.Get(GameClock::kGameYear);
  auto month = globals.Get(GameClock::kGameMonth);
  auto day = globals.Get(GameClock::kGameDay);
  auto hour = globals.Get(GameClock::kGameHour);
  auto after = GameClock::Now();
  REQUIRE(daysPassed);
  REQUIRE(*daysPassed >= static_cast<float>(before.daysPassed) - 0.001f);
  REQUIRE(*daysPassed <= static_cast<float>(after.daysPassed) + 0.001f);
  REQUIRE(year == static_cast<float>(after.year));
  REQUIRE(month == static_cast<float>(after.month));
  REQUIRE(day == static_cast<float>(after.day));
  REQUIRE(hour);
  REQUIRE(*hour >= 0.f);
  REQUIRE(*hour < 24.f);

  REQUIRE_FALSE(globals.Set(GameClock::kGameHour, 3.f));
  REQUIRE_FALSE(globals.Set(GameClock::kGameDaysPassed, 1.f));
  auto stillDays = globals.Get(GameClock::kGameDaysPassed);
  REQUIRE(stillDays);
  REQUIRE(*stillDays > 340.f);
}

TEST_CASE("A quest stage's log entry that asks about the player asks about "
          "the person whose script set the stage",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  // MQ204 stage 200: entry 0 has no conditions, entry 1 holds when the
  // player carries the Elder Scroll.
  constexpr uint32_t kMq204 = 0x2d515;
  constexpr uint32_t kElderScroll = 0x2d513;
  Server server(FragmentsReportingNames(
    "QF_MQ204_0002D515", { "Fragment_17", "Fragment_63" }));
  auto quest = server.World().GetQuests().Get(kMq204);
  REQUIRE(quest);
  auto& anchor = server.World().GetFormAt<MpObjectReference>(0x77d2f);

  using Names = std::vector<std::string>;
  SECTION("Somebody carrying it")
  {
    auto& person = server.AddPerson(anchor, 0xff000000);
    person.AddItem(kElderScroll, 1);
    REQUIRE(quest->SetStage(200, &person));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_17", "Fragment_63" });
  }
  SECTION("Somebody without it")
  {
    auto& person = server.AddPerson(anchor, 0xff000000);
    REQUIRE(quest->SetStage(200, &person));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_17" });
  }
  SECTION("No person set it")
  {
    // The server can't tell, so the entry is not run.
    REQUIRE(quest->SetStage(200, nullptr));
    REQUIRE(FragmentsRun(server) == Names{ "Fragment_17" });
  }
  REQUIRE(quest->IsCompleted());
}

TEST_CASE("The server answers every condition function the masters' quest "
          "log entries use",
          "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  std::set<uint16_t> used, unanswered;
  for (auto& lookup : br.GetDistinctRecordsByType("QUST")) {
    auto quest = reinterpret_cast<const espm::QUST*>(lookup.rec);
    for (auto& stage : quest->GetQuestStages(cache)) {
      for (auto& entry : stage.logEntries) {
        for (auto& condition : entry.conditions) {
          used.insert(condition.ctda.functionIndex);
          if (!QuestConditions::IsKnownFunction(
                condition.ctda.functionIndex)) {
            unanswered.insert(condition.ctda.functionIndex);
          }
        }
      }
    }
  }
  REQUIRE(used.size() == 18);
  REQUIRE(unanswered.empty());
}

TEST_CASE("Quest conditions: OR binds closer than AND, what the server "
          "can't answer is unknown, and a quest script's variables are read",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kMq205 = 0x2d516;
  constexpr uint32_t kTrueGlobal = 0x216a9;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "QF_MQ205_0002D516",
    PexBuilder("QF_MQ205_0002D516", "Quest")
      .Variable("::thornswood_var", "Int")
      .Function({ "Fragment_6", {}, {}, { Assign("::thornswood_var", Int(2)) } })
      .Build());
  Server server(scripts);
  auto quest = server.World().GetQuests().Get(kMq205);
  REQUIRE(quest);
  REQUIRE(quest->Start(nullptr));

  using Kind = QuestConditions::Answer::Kind;
  auto& conditions = server.World().GetQuests().GetConditions();
  const auto answer = [&](std::vector<espm::ConditionRecord> list) {
    return conditions.Evaluate(*quest, list, {}, nullptr);
  };

  // GetStageDone(MQ205, 40) == 1, GetQuestRunning(MQ205) == 1,
  // GetStage(MQ205) >= 50, GetDead == 1 on the subject.
  const auto stage40Done = LogCondition(59, 0x00, 1.f, kMq205, 40);
  const auto running = LogCondition(56, 0x00, 1.f, kMq205);
  const auto atLeast50 = LogCondition(58, 0x60, 50.f, kMq205);
  const auto dead = LogCondition(46, 0x00, 1.f, 0);

  REQUIRE(answer({}).kind == Kind::kHolds);
  REQUIRE(answer({ stage40Done }).kind == Kind::kFails);
  REQUIRE(answer({ running }).kind == Kind::kHolds);
  // (stage 40 done OR running)
  REQUIRE(answer({ Ored(stage40Done), running }).kind == Kind::kHolds);
  // (stage 40 done OR running) AND at least 50
  REQUIRE(answer({ Ored(stage40Done), running, atLeast50 }).kind ==
          Kind::kFails);
  // stage 40 done AND (running OR at least 50)
  REQUIRE(answer({ stage40Done, Ored(running), atLeast50 }).kind ==
          Kind::kFails);
  REQUIRE(answer({ running, Ored(stage40Done), running }).kind ==
          Kind::kHolds);

  // Nobody set the stage, so GetDead has no person to ask about.
  auto unknown = answer({ dead });
  REQUIRE(unknown.kind == Kind::kUnknown);
  REQUIRE(unknown.why.find("no person") != std::string::npos);
  REQUIRE(answer({ Ored(dead), running }).kind == Kind::kHolds);
  REQUIRE(answer({ dead, stage40Done }).kind == Kind::kFails);
  REQUIRE(answer({ dead, running }).kind == Kind::kUnknown);
  // A function the server does not answer.
  // GetCurrentTime (18).
  REQUIRE(answer({ LogCondition(18, 0x00, 0.f, 0) }).kind == Kind::kUnknown);

  // Compared with a global (the Use Global flag): running == TRUEGlobal.
  auto runningIsTrue = LogCondition(56, 0x04, 0.f, kMq205);
  std::memcpy(&runningIsTrue.ctda.comparisonValue, &kTrueGlobal, 4);
  REQUIRE(answer({ runningIsTrue }).kind == Kind::kHolds);
  REQUIRE(server.World().GetGlobalVariables().Set(kTrueGlobal, 0.f));
  REQUIRE(answer({ runningIsTrue }).kind == Kind::kFails);

  // GetVMQuestVariable(MQ205, "::thornswood_var"): 0, then 2 once stage
  // 40's fragment set it.
  auto variableIs0 = LogCondition(629, 0x00, 0.f, kMq205);
  variableIs0.secondStringParameter = "::thornswood_var";
  auto variableIs2 = variableIs0;
  variableIs2.ctda.comparisonValue = 2.f;
  REQUIRE(answer({ variableIs0 }).kind == Kind::kHolds);
  REQUIRE(answer({ variableIs2 }).kind == Kind::kFails);
  REQUIRE(quest->SetStage(40, nullptr));
  REQUIRE(answer({ variableIs0 }).kind == Kind::kFails);
  REQUIRE(answer({ variableIs2 }).kind == Kind::kHolds);
  auto noSuchVariable = variableIs0;
  noSuchVariable.secondStringParameter = "::nothing_var";
  REQUIRE(answer({ noSuchVariable }).kind == Kind::kUnknown);

  // The same tester answers an alias's Match Conditions on a candidate.
  // RadiantReservedMarker 0x2ceaa is in Riverwood by the exterior cell at
  // its position; Riverwood (0x13163) is in Whiterun Hold (0x16772), in
  // Tamriel (0x130ff). The editor location is the one given or a child of
  // it.
  constexpr uint32_t kMarker = 0x2ceaa;
  constexpr uint32_t kInteriorGate = 0x1b1f3;
  const auto answerOn = [&](uint32_t id, bool isLocation,
                            std::vector<espm::ConditionRecord> list) {
    return conditions.Evaluate(*quest, list, { id, isLocation }, nullptr).kind;
  };
  const auto editorLocationIs = [](uint32_t location) {
    return LogCondition(565, 0x00, 1.f, location);
  };
  REQUIRE(answerOn(kMarker, false, { editorLocationIs(0x13163) }) ==
          Kind::kHolds);
  REQUIRE(answerOn(kMarker, false, { editorLocationIs(0x16772) }) ==
          Kind::kHolds);
  REQUIRE(answerOn(kMarker, false, { editorLocationIs(0x130ff) }) ==
          Kind::kHolds);
  REQUIRE(answerOn(kInteriorGate, false, { editorLocationIs(0x13163) }) ==
          Kind::kFails);
  // GetIsReference, and a function about a reference asked of a location.
  REQUIRE(answerOn(kMarker, false,
                   { LogCondition(136, 0x00, 1.f, kMarker) }) == Kind::kHolds);
  REQUIRE(answerOn(0x13163, true, { LogCondition(136, 0x00, 1.f, kMarker) }) ==
          Kind::kFails);
}

// Thornswood #9672. Odin's Latch Crack finds the locks it lowers with an
// alias's Match Conditions: locked, level 100 or lower, not broken, and
// nearer than 640 to its alias for the player. The server answers them from
// the lock it keeps. TreasBanditChest 0x5844f in FortNeugrad02 is locked at
// level 50 (LockTest.cpp).
TEST_CASE("Quest conditions: a lock's state and the distance to another "
          "reference are answered",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kMq205 = 0x2d516;
  constexpr uint32_t kBanditChest = 0x5844f;
  Server server(std::make_shared<MemoryScriptStorage>());
  auto quest = server.World().GetQuests().Get(kMq205);
  REQUIRE(quest);
  auto& chest = server.World().GetFormAt<MpObjectReference>(kBanditChest);
  REQUIRE(chest.IsLocked());

  using Kind = QuestConditions::Answer::Kind;
  auto& conditions = server.World().GetQuests().GetConditions();
  const auto answerOn = [&](uint32_t id,
                            std::vector<espm::ConditionRecord> list) {
    return conditions.Evaluate(*quest, list, { id, false }, nullptr).kind;
  };
  // GetLocked == 1, GetLockLevel <= 100 (0xa0: the <= comparison),
  // GetLockIsBroken == 0.
  const auto locked = LogCondition(5, 0x00, 1.f, 0);
  const auto upTo100 = LogCondition(65, 0xa0, 100.f, 0);
  const auto upTo25 = LogCondition(65, 0xa0, 25.f, 0);
  const auto notBroken = LogCondition(519, 0x00, 0.f, 0);
  REQUIRE(answerOn(kBanditChest, { locked, upTo100, notBroken }) ==
          Kind::kHolds);
  REQUIRE(answerOn(kBanditChest, { upTo25 }) == Kind::kFails);
  chest.SetLocked(false);
  REQUIRE(answerOn(kBanditChest, { locked }) == Kind::kFails);
  chest.SetLocked(true);

  // GetDistance to a reference (0x80: the < comparison): the chest from
  // itself is 0, and nearer than 640.
  REQUIRE(answerOn(kBanditChest,
                   { LogCondition(1, 0x80, 640.f, kBanditChest) }) ==
          Kind::kHolds);
  REQUIRE(answerOn(kBanditChest,
                   { LogCondition(1, 0x80, 0.f, kBanditChest) }) ==
          Kind::kFails);
  // The player's own reference with nobody the quest starts for is unknown.
  REQUIRE(answerOn(kBanditChest, { LogCondition(1, 0x80, 640.f, 0x14) }) ==
          Kind::kUnknown);
}

TEST_CASE("A script the storage lacks is said once per name, not on every "
          "load",
          "[Papyrus][espm]")
{
  // THORNSWOOD (Thornswood #9060). Every load of every reference warned
  // again for each of its scripts the storage did not have, which buried
  // what the warning is for: which game scripts the server still lacks.
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  std::ostringstream out;
  auto logger = std::make_shared<spdlog::logger>(
    "missing-scripts", std::make_shared<spdlog::sinks::ostream_sink_mt>(out));
  logger->set_pattern("%v");
  server.partOne->AttachLogger(logger);

  // The critter spawner from the test above, with no CritterSpawn given.
  auto& critters = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  auto& visitor = server.AddPerson(critters, 0xff000000);
  MpObjectReference::Subscribe(&critters, &visitor);
  REQUIRE_FALSE(critters.HasScript("CritterSpawn"));

  auto said = [&out](const std::string& line) {
    const auto text = out.str();
    size_t count = 0;
    for (auto at = text.find(line); at != std::string::npos;
         at = text.find(line, at + 1)) {
      ++count;
    }
    return count;
  };
  // The names are said as the reference's record gives them: the critter
  // spawner holds critterSpawn01 and critterspawn.
  INFO("The world said: " << out.str());
  REQUIRE(said("Script 'critterspawn' not found in the script storage") == 1);
  REQUIRE(said("Script 'critterSpawn01' not found in the script storage") ==
          1);
  REQUIRE_THAT(out.str(),
               Catch::Matchers::ContainsSubstring(
                 "first on 77d2f; said once per script"));

  // Any later asker, under any case, is not told to say it again; another
  // name is, once; and another world starts again.
  REQUIRE_FALSE(server.World().FirstAskForMissingScript("critterspawn"));
  REQUIRE(server.World().FirstAskForMissingScript("ThornswoodNotAScript"));
  REQUIRE_FALSE(
    server.World().FirstAskForMissingScript("ThornswoodNotAScript"));
  WorldState another;
  REQUIRE(another.FirstAskForMissingScript("CritterSpawn"));
}

// THORNSWOOD (Thornswood #9889). An effect whose own script places a creature
// names none in its record: Odin's Simulacrum and Exhume Wolf, Dawnguard's
// werewolf howl. Every client blocks script events, so nobody's game placed
// it, and the server started an effect's scripts for food and potions only.
namespace server_scripts_test {

// A spell of Skyrim.esm cast at somebody, whose one effect is a script and
// asks no conditions: MGAppBSpell02 (fire and forget, aimed, an hour long).
constexpr uint32_t kScriptedSpell = 0x106b10;
constexpr uint32_t kScriptedEffect = 0x106b11;
constexpr const char* kScriptedEffectScript = "MGRAppBSpell2EffectScript";
constexpr uint32_t kLeveledBandit = 0x3decb; // LvlBanditMelee1H

// What Odin's ODN_IllusorySimulacrum_Script does, function by function.
std::shared_ptr<MemoryScriptStorage> SimulacrumScripts(
  std::vector<PexInstruction> extra = {})
{
  auto scripts = std::make_shared<MemoryScriptStorage>();
  std::vector<PexInstruction> start = {
    Report("start", Id("akTarget")),
    CallMethod("GetBaseObject", "akTarget", "base"),
    CallMethod("PlaceActorAtMe", "akTarget", "::ghost_var",
               { Id("base"), Int(0), PexValue{} }),
    CallMethod("SetGhost", "::ghost_var", "::NoneVar", { Int(1) }),
    CallMethod("SetPlayerTeammate", "::ghost_var", "::NoneVar",
               { Int(1), Int(0) }),
    CallMethod("IsHostileToActor", "akTarget", "hostile", { Id("akCaster") }),
    Report("hostile", Id("hostile")),
    CallMethod("StartCombat", "::ghost_var", "::NoneVar", { Id("akTarget") }),
    CallMethod("StartCombat", "akTarget", "::NoneVar", { Id("akCaster") }),
    Report("ghost", Id("::ghost_var")),
  };
  start.insert(start.end(), extra.begin(), extra.end());
  scripts->Put(
    kScriptedEffectScript,
    PexBuilder(kScriptedEffectScript, "ActiveMagicEffect")
      .Variable("::ghost_var", "ObjectReference")
      .Function({ "OnEffectStart",
                  { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
                  { { "base", "Form" }, { "hostile", "Bool" } },
                  start })
      .Function(
        { "OnEffectFinish",
          { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
          { { "moving", "Bool" } },
          { CallMethod("IsInKillmove", "akCaster", "moving"),
            Report("finish", Id("moving")),
            CallMethod("Delete", "::ghost_var", "::NoneVar") } })
      .Build());
  return scripts;
}

// Stands in for the gamemode, which makes the creature the server's to run.
class PlacedActorListener : public FakeListener
{
public:
  explicit PlacedActorListener(WorldState& worldState_)
    : worldState(worldState_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onEffectPlacedActor") {
      heard.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      worldState.GetFormAt<MpActor>(heard.back().at(0).get<uint32_t>())
        .SetServerControlled(true);
    }
    return true;
  }

  std::vector<nlohmann::json> heard;

private:
  WorldState& worldState;
};

// A person with the scripted spell in the right hand, on user 0, and a
// bandit the server runs beside them.
struct SpellFight : Server
{
  std::shared_ptr<PlacedActorListener> listener =
    std::make_shared<PlacedActorListener>(partOne->worldState);
  MpActor* caster = nullptr;
  MpActor* bandit = nullptr;

  explicit SpellFight(const std::shared_ptr<MemoryScriptStorage>& scripts)
    : Server(scripts)
  {
    AttachSkyrimFiles(*partOne);
    partOne->SetDamageFormula(std::make_unique<TES5DamageFormula>());
    partOne->AddListener(listener);
    DoConnect(*partOne, 0);
    partOne->CreateActor(0xff000001, { 0.f, 0.f, 0.f }, 0.f, 0x3c);
    caster = &World().GetFormAt<MpActor>(0xff000001);
    GiveStoredAppearance(*caster, NordAppearance());
    partOne->SetUserActor(0, 0xff000001);
    caster->AddSpell(kScriptedSpell);
    Equipment eq = caster->GetEquipment();
    eq.rightSpell = kScriptedSpell;
    caster->SetEquipment(eq);
    bandit = &AddBandit(0xff000002);
  }

  MpActor& AddBandit(uint32_t formId)
  {
    World().AddForm(std::make_unique<MpActor>(
                      LocationalData{ { 50.f, 0.f, 0.f }, NiPoint3(),
                                      caster->GetCellOrWorld() },
                      FormCallbacks::DoNothing(), kLeveledBandit),
                    formId);
    auto& res = World().GetFormAt<MpActor>(formId);
    res.SetServerControlled(true);
    return res;
  }

  void Cast()
  {
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.target = 0;
    cast.data.spell = kScriptedSpell;
    cast.data.castingSource = 1;
    RawMessageData raw;
    raw.userId = 0;
    partOne->GetActionListener().OnSpellCast(raw, cast);
  }

  void HitWithSpell(uint32_t targetId)
  {
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = targetId;
    hit.data.source = kScriptedSpell;
    RawMessageData raw;
    raw.userId = 0;
    partOne->GetActionListener().OnHit(raw, hit);
  }
};

}

TEST_CASE("A spell that lands starts its effect's script on the server, and "
          "the gamemode hears what it placed",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  auto& world = fight.World();

  // The caster's effect is hostile: the one it lands on is in a fight with
  // them, as IsHostileToActor answers.
  fight.bandit->RecordServerCombatTarget(fight.caster->GetFormId());
  fight.Cast();
  REQUIRE(fight.Reported("start").empty());
  fight.HitWithSpell(fight.bandit->GetFormId());

  REQUIRE(FormIdOf(fight.Reported("start").at(0)) ==
          fight.bandit->GetFormId());
  REQUIRE(static_cast<bool>(fight.Reported("hostile").at(0)));
  const uint32_t ghostId = FormIdOf(fight.Reported("ghost").at(0));
  auto& ghost = world.GetFormAt<MpActor>(ghostId);
  REQUIRE(fight.listener->heard ==
          std::vector<nlohmann::json>{ { ghostId, fight.caster->GetFormId(),
                                         fight.bandit->GetFormId(),
                                         kScriptedEffect, 3600.f } });

  // The copy is of the very bandit it was cast at.
  REQUIRE(ghost.GetBaseId() == kLeveledBandit);
  REQUIRE_FALSE(ghost.GetTemplateChain().empty());
  REQUIRE(ghost.GetTemplateChain() == fight.bandit->GetTemplateChain());
  REQUIRE(ghost.GetServerCombatTarget() == fight.bandit->GetFormId());

  // Nothing hurts a ghost.
  REQUIRE(ghost.IsGhost());
  ActorValues hurt = ghost.GetActorValues();
  hurt.healthPercentage = 0.f;
  ghost.NetSetPercentages(
    hurt, fight.bandit,
    std::vector<espm::ActorValue>{ espm::ActorValue::Health });
  REQUIRE(ghost.GetActorValues().healthPercentage == 1.f);
  REQUIRE_FALSE(ghost.IsDead());

  // One cast lands once on an actor.
  fight.HitWithSpell(fight.bandit->GetFormId());
  REQUIRE(fight.Reported("start").size() == 1);
  // An area spell lands on each it reaches.
  auto& second = fight.AddBandit(0xff000003);
  fight.HitWithSpell(second.GetFormId());
  REQUIRE(fight.Reported("start").size() == 2);
  // And the next cast lands on the first again.
  fight.Cast();
  fight.HitWithSpell(fight.bandit->GetFormId());
  REQUIRE(fight.Reported("start").size() == 3);

  // The target's death ends its effects, which takes both copies away; the
  // other bandit's stays.
  auto& effects = world.GetMagicEffectScripts();
  REQUIRE(effects.EffectsOn(fight.bandit->GetFormId()).size() == 2);
  fight.bandit->Kill(fight.caster);
  REQUIRE(fight.Reported("finish").size() == 2);
  REQUIRE_FALSE(static_cast<bool>(fight.Reported("finish").at(0)));
  REQUIRE(effects.EffectsOn(fight.bandit->GetFormId()).empty());
  REQUIRE(effects.EffectsOn(second.GetFormId()).size() == 1);
  const auto gone = world.LookupFormById(ghostId);
  REQUIRE((!gone || gone->AsObjectReference()->IsDeleted()));

  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A hit with a spell nobody cast starts no script",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  fight.HitWithSpell(fight.bandit->GetFormId());
  REQUIRE(fight.Reported("start").empty());
  REQUIRE(fight.listener->heard.empty());
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("An effect whose script calls what the server lacks does not start "
          "by half when its spell lands",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts(
    { CallMethod("ThornswoodNoSuchNative", "akTarget", "::NoneVar") }));
  auto& effects = fight.World().GetMagicEffectScripts();
  REQUIRE_FALSE(effects.CanRunWhole(kScriptedEffect));
  fight.Cast();
  fight.HitWithSpell(fight.bandit->GetFormId());
  REQUIRE(fight.Reported("start").empty());
  REQUIRE(fight.listener->heard.empty());
  DoDisconnect(*fight.partOne, 0);

  // An effect without a script has nothing to run.
  REQUIRE_FALSE(effects.CanRunWhole(0x13cab)); // FireDamageFFAimed
  SpellFight whole(SimulacrumScripts());
  REQUIRE(whole.World().GetMagicEffectScripts().CanRunWhole(kScriptedEffect));
  DoDisconnect(*whole.partOne, 0);
}

TEST_CASE("PlaceActorAtMe makes no copy of a person", "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  auto& other = fight.AddPerson(*fight.caster, 0xff000004);
  fight.Cast();
  fight.HitWithSpell(other.GetFormId());
  REQUIRE(fight.Reported("start").size() == 1);
  REQUIRE(FormIdOf(fight.Reported("ghost").at(0)) == 0);
  REQUIRE(fight.listener->heard.empty());
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A cast lands until its projectile has flown its range, or until "
          "the spell is cast again",
          "[SpellLanding]")
{
  using namespace std::chrono_literals;
  MpActor actor(LocationalData(), FormCallbacks::DoNothing());
  const auto start = std::chrono::system_clock::time_point{ 1000s };
  constexpr uint32_t kSpell = 0x100, kOther = 0x101, kA = 1, kB = 2;

  REQUIRE_FALSE(actor.TakeSpellLanding(kSpell, kA, start));
  actor.RecordSpellInFlight(kSpell, 1.f, start + 5s, start);
  REQUIRE_FALSE(actor.TakeSpellLanding(kOther, kA, start));

  // Two in the air: each lands once on an actor, the oldest first.
  actor.RecordSpellInFlight(kSpell, 2.f, start + 6s, start + 1s);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start + 2s) == 1.f);
  REQUIRE(actor.TakeSpellLanding(kSpell, kB, start + 2s) == 1.f);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start + 2s) == 2.f);
  REQUIRE_FALSE(actor.TakeSpellLanding(kSpell, kA, start + 2s));

  // The first has flown its range; the newest still lands, however late the
  // hit is told.
  REQUIRE(actor.TakeSpellLanding(kSpell, kB, start + 60s) == 2.f);
  REQUIRE_FALSE(actor.TakeSpellLanding(kSpell, kB, start + 60s));
}

TEST_CASE("An effect lands on whoever its conditions and its level allow",
          "[SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  auto& world = fight.World();
  const auto lookup =
    world.GetEspm().GetBrowser().LookupById(kScriptedEffect);
  auto holds = [&](std::vector<espm::ConditionRecord> conditions,
                   std::vector<uint32_t> landed = {}) {
    return PerkEntryPoints::LandingConditionsHold(
      *fight.caster, *fight.bandit, lookup, kScriptedEffect, conditions,
      landed);
  };
  constexpr uint32_t kActorTypeUndead = 0x13796, kMagicInfluence = 0x78098;

  // Simulacrum's: not a summon, not undead, not essential, and the keyword
  // of the effect that tried the level before it.
  REQUIRE(holds({}));
  REQUIRE(holds({ LogCondition(700, 0x00, 0.f, 0),
                  LogCondition(560, 0x00, 0.f, kActorTypeUndead),
                  LogCondition(715, 0x00, 0.f, 0),
                  LogCondition(354, 0x00, 0.f, 0) }));
  const auto tested = LogCondition(699, 0x00, 1.f, kMagicInfluence);
  REQUIRE_FALSE(holds({ tested }));
  REQUIRE(holds({ tested }, { kMagicInfluence }));
  REQUIRE_FALSE(holds({ LogCondition(46, 0x00, 1.f, 0) })); // GetDead

  // A summon is commanded.
  fight.bandit->SetPropertyValueDump("thornswoodNpcSummon",
                                     R"({"caster":4278190081})", false,
                                     false);
  REQUIRE_FALSE(holds({ LogCondition(700, 0x00, 0.f, 0) }));

  // A condition the server has no answer to lands nothing.
  REQUIRE_FALSE(holds({ LogCondition(18, 0x00, 0.f, 0) })); // GetCurrentTime

  // EncWolf's record says level 2, and a person is level 1.
  REQUIRE(PerkEntryPoints::LevelOf(*fight.caster) == 1u);
  world.AddForm(std::make_unique<MpActor>(
                  LocationalData{ fight.caster->GetPos(), NiPoint3(),
                                  fight.caster->GetCellOrWorld() },
                  FormCallbacks::DoNothing(), 0x23abe),
                0xff000005);
  REQUIRE(PerkEntryPoints::LevelOf(world.GetFormAt<MpActor>(0xff000005)) ==
          2u);
  DoDisconnect(*fight.partOne, 0);
}
