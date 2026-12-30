#include "ActionListener.h"
#include "ActiveEffects.h"
#include "MerchantTransferController.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "CreateActorMessage.h"
#include "GameClock.h"
#include "GlobalVariables.h"
#include "HitMessage.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "MpChangeForms.h"
#include "PerkEntryPoints.h"
#include "Quests.h"
#include "ScriptVariablesHolder.h"
#include "ScriptedCast.h"
#include "SoulTrap.h"
#include "SpellCastMessage.h"
#include "SpellLanding.h"
#include "UpdateAnimationMessage.h"
#include "UpdatePropertyMessage.h"
#include "database_drivers/FileDatabase.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/QUST.h"
#include "papyrus-vm/Reader.h"
#include "papyrus-vm/VirtualMachine.h"
#include "save_storages/AsyncSaveStorage.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include "script_storages/AssetsScriptStorage.h"
#include "script_storages/CombinedScriptStorage.h"
#include "script_storages/DirectoryScriptStorage.h"
#include "script_storages/IScriptStorage.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <spdlog/sinks/ostream_sink.h>
#include <sstream>
#include <string>
#include <utility>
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
// name), a string, an int or a float.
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

PexValue Float(float value)
{
  int32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return { 4, "", bits };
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
constexpr uint8_t kOpPropGet = 0x1c;
constexpr uint8_t kOpPropSet = 0x1d;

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

// result = object.property
PexInstruction PropGet(const std::string& property, const std::string& object,
                       const std::string& result)
{
  return { kOpPropGet, { Id(property), Id(object), Id(result) }, false, {} };
}

// object.property = value
PexInstruction PropSet(const std::string& property, const std::string& object,
                       PexValue value)
{
  return {
    kOpPropSet, { Id(property), Id(object), std::move(value) }, false, {}
  };
}

// variable = value
PexInstruction Assign(const std::string& variable, PexValue value)
{
  return { kOpAssign, { Id(variable), std::move(value) }, false, {} };
}

// variable = a + b, whole numbers.
PexInstruction IAdd(const std::string& variable, PexValue a, PexValue b)
{
  return { 0x01, { Id(variable), std::move(a), std::move(b) }, false, {} };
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
// with one object, the variables given (each starting at its type's empty
// value), the auto properties given and the functions given, in the empty
// state or in the named states given, starting in its auto state.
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

  // A function of the named state.
  PexBuilder& StateFunction(std::string stateName, PexFunction function)
  {
    for (auto& [name, list] : states) {
      if (name == stateName) {
        list.push_back(std::move(function));
        return *this;
      }
    }
    states.push_back({ std::move(stateName), { std::move(function) } });
    return *this;
  }

  // The state the script starts in.
  PexBuilder& AutoState(std::string stateName)
  {
    autoState = std::move(stateName);
    return *this;
  }

  PexBuilder& Variable(std::string variableName, std::string typeName)
  {
    variables.push_back({ std::move(variableName), std::move(typeName) });
    return *this;
  }

  // An auto property, with its variable "::Name_var".
  PexBuilder& Property(std::string propertyName, std::string typeName)
  {
    Variable("::" + propertyName + "_var", typeName);
    properties.push_back({ std::move(propertyName), std::move(typeName) });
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
    U16(body, Index(autoState)); // auto state
    U16(body, static_cast<uint16_t>(variables.size()));
    for (auto& [variableName, typeName] : variables) {
      U16(body, Index(variableName));
      U16(body, Index(typeName));
      U32(body, 0);       // user flags
      body.push_back(0);  // no value: the type's empty value
    }
    U16(body, static_cast<uint16_t>(properties.size()));
    for (auto& [propertyName, typeName] : properties) {
      U16(body, Index(propertyName));
      U16(body, Index(typeName));
      U16(body, Index("")); // docstring
      U32(body, 0);         // user flags
      body.push_back(7);    // read, write, auto
      U16(body, Index("::" + propertyName + "_var"));
    }
    std::vector<std::pair<std::string, std::vector<PexFunction>>> all = {
      { "", functions }
    };
    all.insert(all.end(), states.begin(), states.end());
    U16(body, static_cast<uint16_t>(all.size())); // states
    for (auto& [stateName, stateFunctions] : all) {
      U16(body, Index(stateName));
      U16(body, static_cast<uint16_t>(stateFunctions.size()));
      for (auto& function : stateFunctions) {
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
            Value(body,
                  PexValue{
                    3, "", static_cast<int32_t>(instruction.varargs.size()) });
            for (auto& arg : instruction.varargs) {
              Value(body, arg);
            }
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
      case 4:
        U32(out, static_cast<uint32_t>(value.integer));
        break;
      default:
        break;
    }
  }

  std::string name, parent;
  std::vector<PexFunction> functions;
  std::vector<std::pair<std::string, std::vector<PexFunction>>> states;
  std::string autoState;
  std::vector<std::pair<std::string, std::string>> variables;
  std::vector<std::pair<std::string, std::string>> properties;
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

// THORNSWOOD (Thornswood #8190). Once the lookup has walked through
// the last parent, keep the receiver that the script actually called.
TEST_CASE("A missing method names its original receiver", "[Papyrus]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("Actor", PexBuilder("Actor", "ObjectReference").Build());
  scripts->Put("ObjectReference", PexBuilder("ObjectReference", "Form").Build());
  scripts->Put("Form", PexBuilder("Form", "").Build());
  Server server(scripts);
  auto& spawner = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  auto& visitor = server.AddPerson(spawner, 0xff000000);
  auto& vm = server.World().GetPapyrusVm();
  auto actor = visitor.ToGameObject();
  std::vector<VarValue> args;

  struct RestoreLogger
  {
    std::shared_ptr<spdlog::logger> old = spdlog::default_logger();
    ~RestoreLogger() { spdlog::set_default_logger(old); }
  } guard;
  std::ostringstream out;
  auto logger = std::make_shared<spdlog::logger>(
    "missing-call", std::make_shared<spdlog::sinks::ostream_sink_mt>(out));
  logger->set_pattern("%v");
  spdlog::set_default_logger(logger);
  CHECK(vm.CallMethod(actor.get(), "MissingCall", args) == VarValue::None());
  CHECK(out.str().find("Method not found - 'Actor.MissingCall'") !=
        std::string::npos);
}

// THORNSWOOD (Thornswood #8190). Which of the game's thousands of scripts
// makes the call is what decides the answer it needs.
TEST_CASE("A missing method names the script that called it", "[Papyrus]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("TwAsker",
               PexBuilder("TwAsker", "")
                 .Function({ "Ask",
                             { { "who", "Actor" } },
                             {},
                             { CallMethod("MissingCall", "who", "::NoneVar") } })
                 .Build());
  Server server(scripts);
  server.World().AddForm(
    std::make_unique<MpActor>(LocationalData{ {}, {}, FormDesc::Tamriel() },
                              FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = server.World().GetFormAt<MpActor>(0xff000000);

  struct RestoreLogger
  {
    std::shared_ptr<spdlog::logger> old = spdlog::default_logger();
    ~RestoreLogger() { spdlog::set_default_logger(old); }
  } guard;
  std::ostringstream out;
  auto logger = std::make_shared<spdlog::logger>(
    "missing-caller", std::make_shared<spdlog::sinks::ostream_sink_mt>(out));
  logger->set_pattern("%v");
  spdlog::set_default_logger(logger);
  std::vector<VarValue> args{ VarValue(actor.ToGameObject()) };
  server.World().GetPapyrusVm().CallStatic("TwAsker", "Ask", args);
  INFO(out.str());
  CHECK(out.str().find("Method not found - 'Actor.MissingCall', called by "
                       "TwAsker") != std::string::npos);
}

TEST_CASE("CritterSpawn sees the arriving player and the Largashbur "
          "ritual trigger sees the player crossing it",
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
      .Function({ "OnTrigger",
                  { { "ActionRef", "ObjectReference" } },
                  { { "stage", "Int" },
                    { "atubName", "String" },
                    { "player", "Actor" } },
                  { Report("da06 source", Id("ActionRef")),
                    CallMethod("GetStage", "::DA06_var", "stage"),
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

  // Skyrim.esm's critter spawner in Tamriel and the DA06 scene trigger
  // inside Largashbur Longhouse.
  auto& critters = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  auto& trigger = server.World().GetFormAt<MpObjectReference>(0xeab2b);

  auto& visitor = server.AddPerson(critters, 0xff000000);
  MpObjectReference::Subscribe(&critters, &visitor);
  REQUIRE(critters.HasScript("CritterSpawn"));
  auto critterPlayer = server.Reported("critter player");
  REQUIRE(critterPlayer.size() == 1);
  REQUIRE(GetFormPtr<MpActor>(critterPlayer[0]) == &visitor);

  // Thornswood #8192. An OnLoad probe would pass even if nobody ever
  // reached OnTrigger. Walk through the placed volume with another player.
  const auto center = trigger.GetPos();
  const auto outside = center + NiPoint3{ 700, 0, 0 };
  REQUIRE(trigger.IsPointInsidePrimitive(center));
  REQUIRE_FALSE(trigger.IsPointInsidePrimitive(outside));
  auto& other = server.AddPerson(trigger, 0xff000001);
  other.SetPos(outside);
  server.World().Tick();
  REQUIRE(trigger.HasScript("DA06PreRitualSceneTriggerScript"));
  REQUIRE(server.Reported("da06 source").empty());

  other.SetPos(center);
  server.World().Tick();
  REQUIRE(server.Reported("da06 source").size() == 1);
  REQUIRE(GetFormPtr<MpActor>(server.Reported("da06 source")[0]) == &other);
  // DA06 has not started: its stage is the quest's own, 0.
  REQUIRE(server.Reported("da06 stage").size() == 1);
  REQUIRE(static_cast<int32_t>(server.Reported("da06 stage")[0]) == 0);
  // The Atub property names DA06's alias 0, not the quest.
  REQUIRE(server.Reported("atub").size() == 1);
  REQUIRE(std::string(static_cast<const char*>(
            server.Reported("atub")[0])) == "DA06AtubAlias");
  REQUIRE(GetFormPtr<MpActor>(server.Reported("da06 player").at(0)) ==
          &other);

  other.SetPos(outside);
  server.World().Tick();
  CHECK(server.Reported("da06 source").size() == 1);
}

// Thornswood #9953. Halldir's Cairn and Fellglow Keep: enemies whose
// defaultCounterIncrementOnDeath adds to the counter they link to under the
// counterLinkedRefName keyword, which opens what waits for the fight.
TEST_CASE(
  "An enemy's scripts hear that it is dying and dead, and by whom, and "
  "find the counter it links to",
  "[Death][Papyrus][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kHalldirEnemy = 0xb2821, kHalldirCounter = 0x65c00;
  constexpr uint32_t kFellglowEnemy = 0x7398c, kFellglowCounter = 0x8a1b3;

  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "defaultCounterIncrementOnDeath",
    PexBuilder("defaultCounterIncrementOnDeath", "ObjectReference")
      .Function({ "OnDying",
                  { { "akKiller", "Actor" } },
                  {},
                  { Report("dying", Id("akKiller")) } })
      .Function({ "OnDeath",
                  { { "akKiller", "Actor" } },
                  { { "counter", "ObjectReference" } },
                  { Report("dead", Id("akKiller")),
                    CallMethod("GetLinkedRef", "self", "counter",
                               { Id("::counterLinkedRefName_var") }),
                    Report("counter", Id("counter")) } })
      .Build());
  Server server(scripts);
  auto& world = server.World();
  world.npcEnabled = true;
  world.npcAllowEssential = true;
  world.npcAllowCrimeFaction = true;
  world.npcSettings["Skyrim.esm"].spawnInInterior = true;

  auto& enemy = world.GetFormAt<MpActor>(kHalldirEnemy);
  auto& person = server.AddPerson(enemy, 0xff000000);
  enemy.Kill(&person);
  REQUIRE(enemy.IsDead());
  REQUIRE(server.hits->size() == 3);
  CHECK(server.hits->at(0).tag == "dying");
  CHECK(FormIdOf(server.hits->at(0).value) == person.GetFormId());
  CHECK(server.hits->at(1).tag == "dead");
  CHECK(FormIdOf(server.hits->at(1).value) == person.GetFormId());
  CHECK(FormIdOf(server.Reported("counter").at(0)) == kHalldirCounter);

  // Killed by nobody (a trap, a staff command): None, and only once.
  server.hits->clear();
  auto& other = world.GetFormAt<MpActor>(kFellglowEnemy);
  other.SetIsDead(true);
  other.SetIsDead(true);
  REQUIRE(server.hits->size() == 3);
  CHECK(server.Reported("dying").at(0) == VarValue::None());
  CHECK(server.Reported("dead").at(0) == VarValue::None());
  // This one has another link after the counter's, under another keyword.
  CHECK(FormIdOf(server.Reported("counter").at(0)) == kFellglowCounter);
}

// Thornswood #9953. Kolbjorn Barrow's turning door takes its first pose in
// OnCellAttach; #8493: a dart trap shoots while its cell is attached.
TEST_CASE("Scripts hear their cell attached as the first person comes and "
          "detached as the last one goes",
          "[CellAttach][Papyrus][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kDoor = 0x4020d66;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "DLC2norRotatingDoorSCRIPT",
    PexBuilder("DLC2norRotatingDoorSCRIPT", "ObjectReference")
      .Function({ "OnInit", {}, {}, { Report("init", Id("self")) } })
      .Function({ "OnCellAttach", {}, {}, { Report("attach", Id("self")) } })
      .Function({ "OnCellDetach", {}, {}, { Report("detach", Id("self")) } })
      .Function({ "OnLoad", {}, {}, { Report("load", Id("self")) } })
      .Build());
  Server server(scripts);
  auto& world = server.World();
  auto& door = world.GetFormAt<MpObjectReference>(kDoor);
  const auto tags = [&] {
    std::vector<std::string> res;
    for (auto& hit : *server.hits) {
      // Five more of these doors stand in the same cell.
      if (FormIdOf(hit.value) == kDoor) {
        res.push_back(hit.tag);
      }
    }
    server.hits->clear();
    return res;
  };
  using Tags = std::vector<std::string>;

  const auto leave = [](MpActor& person) {
    person.UnsubscribeFromAll();
    person.RemoveFromGridAndUnsubscribeAll();
  };
  auto& first = server.AddPerson(door, 0xff000000);
  auto& second = server.AddPerson(door, 0xff000001);
  first.ForceSubscriptionsUpdate();
  CHECK(tags() == Tags{ "init", "attach", "load" });
  second.ForceSubscriptionsUpdate();
  leave(first);
  server.partOne->Tick();
  CHECK(tags() == Tags{});

  // Away and back before the tick, as a change of character: never gone.
  leave(second);
  second.ForceSubscriptionsUpdate();
  server.partOne->Tick();
  CHECK(tags() == Tags{});

  leave(second);
  CHECK(tags() == Tags{});
  server.partOne->Tick();
  CHECK(tags() == Tags{ "detach" });
  first.ForceSubscriptionsUpdate();
  CHECK(tags() == Tags{ "attach" });

  // Logging out switches a person off.
  first.Disable();
  server.partOne->Tick();
  CHECK(tags() == Tags{ "detach" });
  second.ForceSubscriptionsUpdate();
  CHECK(tags() == Tags{ "attach" });
}

// Thornswood #10118. Like the chaurus cocoon leaving its Ready state,
// activate the same reference while its OnActivate is still running. Bound
// the callback so the regression reports the second entry without looping.
TEST_CASE("A script that activates its own trap hears each press once",
          "[Trap][Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "DartTrap",
    PexBuilder("DartTrap", "ObjectReference")
      .Function({ "OnActivate",
                  { { "source", "ObjectReference" } },
                  {},
                  { CallStatic("ThornswoodTestProbe", "PressAgain", "::NoneVar",
                               { Id("source") }) } })
      .Build());
  Server server(scripts);
  auto& trap = server.World().GetFormAt<MpObjectReference>(0x39fdd);
  auto& lever = server.World().GetFormAt<MpObjectReference>(0xaa8c3);
  int presses = 0;
  server.World().GetPapyrusVm().RegisterFunction(
    "ThornswoodTestProbe", "PressAgain", FunctionType::GlobalFunction,
    [&](VarValue, std::vector<VarValue> args) {
      if (++presses == 1) {
        CHECK(FormIdOf(args.at(0)) == lever.GetFormId());
        trap.Activate(trap);
      }
      return VarValue::None();
    });
  trap.Activate(lever);
  REQUIRE(presses == 1);
  trap.Activate(lever);
  REQUIRE(presses == 2);
}

// Thornswood #8771. What a placed thing's record says of the scripts of the
// thing it is a copy of. In Folgunthur's catacombs the levers' own two scripts
// are taken off, and the script of the four gates moves them.
TEST_CASE("A script its place takes off a thing does not run there",
          "[Papyrus][espm][8771]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  for (const char* name :
       { "NorLever01SCRIPT", "TrapLever", "defaultPillarPuzzleLever",
         "HallofStoriesDiskScript" }) {
    scripts->Put(name,
                 PexBuilder(name, "ObjectReference")
                   .Function({ "OnReset", {}, {}, { Report(name, Int(1)) } })
                   .Build());
  }
  Server server(scripts);
  const auto heard = [&](uint32_t formId) {
    server.hits->clear();
    server.World().GetFormAt<MpObjectReference>(formId).SendPapyrusEvent(
      "OnReset");
    std::multiset<std::string> res;
    for (auto& hit : *server.hits) {
      res.insert(hit.tag);
    }
    return res;
  };
  using Scripts = std::multiset<std::string>;

  // A lever whose record says nothing, and one that says it keeps both.
  CHECK(heard(0xbc8b8) == Scripts{ "NorLever01SCRIPT", "TrapLever" });
  CHECK(heard(0x18025) == Scripts{ "NorLever01SCRIPT", "TrapLever" });
  // A lever of Folgunthur's gates: both taken off.
  CHECK(heard(0xadba3) == Scripts{});
  // Bleak Falls Barrow's lever: TrapLever off, written "traplever" there, and
  // the puzzle's own script on.
  CHECK(heard(0xaa8c3) == Scripts{ "defaultPillarPuzzleLever" });
  // One script written in two cases is one script: "traplever" on another
  // pillar lever, "hallofstoriesdiskscript" on a claw door's ring.
  CHECK(heard(0xb6423) == Scripts{ "defaultPillarPuzzleLever", "TrapLever" });
  CHECK(heard(0x7c259) == Scripts{ "HallofStoriesDiskScript" });
}

// Thornswood #8493. Bleak Falls Barrow's pillar lever aa8c3 activates four
// dart traps when it is pulled with the pillars wrong. What DartTrap asks of
// the engine: its level, and its weapon to go off at one of its ports.
TEST_CASE("A dart trap finds its level and shoots in the game of who is near",
          "[Trap][Papyrus][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kLever = 0xaa8c3, kTrap = 0x39fdd, kPort = 0x375fa;
  constexpr uint32_t kLowestDart = 0x142e3, kDartAmmo = 0x236dd;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "DartTrap",
    PexBuilder("DartTrap", "ObjectReference")
      .Function(
        { "OnActivate",
          { { "akActivator", "ObjectReference" } },
          { { "level", "Int" },
            { "easy", "Int" },
            { "port", "ObjectReference" } },
          { CallMethod("CalculateEncounterLevel", "self", "level", { Int(4) }),
            Report("level", Id("level")),
            CallMethod("CalculateEncounterLevel", "self", "easy", { Int(0) }),
            Report("easy", Id("easy")),
            CallMethod("GetNthLinkedRef", "self", "port", { Int(1) }),
            CallMethod("Fire", "::LvlWeapon1_var", "::NoneVar",
                       { Id("port"), Id("::dartAmmo_var") }) } })
      .Build());
  Server server(scripts);
  auto& p = *server.partOne;
  auto& trap = server.World().GetFormAt<MpObjectReference>(kTrap);
  DoConnect(p, 0);
  p.CreateActor(0xff000000, trap.GetPos(), 0.f,
                trap.GetCellOrWorld().ToFormId(server.World().espmFiles), 42);
  p.SetUserActor(0, 0xff000000);
  p.Messages().clear();

  trap.Activate(server.World().GetFormAt<MpObjectReference>(kLever));

  // BleakFallsBarrowZone starts at level 6, and easy is a third of it.
  REQUIRE(server.Reported("level").size() == 1);
  CHECK(static_cast<int32_t>(server.Reported("level")[0]) == 6);
  CHECK(static_cast<int32_t>(server.Reported("easy").at(0)) == 1);
  p.Tick(); // sends the messages
  std::vector<nlohmann::json> shots;
  for (const auto& m : p.Messages()) {
    if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
        m.j["class"] == "Weapon") {
      shots.push_back(m.j);
    }
  }
  REQUIRE(shots.size() == 1);
  CHECK(shots[0]["function"] == "Fire");
  CHECK(shots[0]["selfId"] == kLowestDart);
  CHECK(shots[0]["arguments"][0]["formId"] == kPort);
  CHECK(shots[0]["arguments"][1]["formId"] == kDartAmmo);
  CHECK(shots[0]["arguments"][1]["type"] == "Ammo");

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

// THORNSWOOD (Thornswood #8190). A script stops one playback, even after
// the source has left view. Never mistake a new listener for the old one.
TEST_CASE("A script stops the exact sound it played", "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  auto& p = *server.partOne;
  auto& world = server.World();
  auto& vm = world.GetPapyrusVm();
  auto& source = world.GetFormAt<MpObjectReference>(0x77d2f);
  std::vector<VarValue> forms{ VarValue(0xf59) };
  auto sound = vm.CallStatic("Game", "GetFormEx", forms);
  auto record = static_cast<IGameObject*>(sound);
  REQUIRE(record);
  std::vector<VarValue> args{ VarValue(source.ToGameObject()) };
  auto play = [&]() {
    return static_cast<int>(vm.CallMethod(record, "Play", args));
  };
  auto stop = [&](int key) {
    std::vector<VarValue> ids{ VarValue(key) };
    vm.CallStatic("Sound", "StopInstance", ids);
  };
  CHECK(play() == -1);
  DoConnect(p, 0);
  p.CreateActor(0xff000000, source.GetPos(), 0.f,
                source.GetCellOrWorld().ToFormId(world.espmFiles), 42);
  auto& visitor = world.GetFormAt<MpActor>(0xff000000);
  p.SetUserActor(0, visitor.GetFormId());
  MpObjectReference::Subscribe(&source, &visitor);
  p.Messages().clear();
  auto first = play();
  auto second = play();
  REQUIRE(first > 0);
  CHECK(second != first);
  MpObjectReference::Unsubscribe(&source, &visitor);
  DoConnect(p, 1);
  p.CreateActor(0xff000001, source.GetPos(), 0.f,
                source.GetCellOrWorld().ToFormId(world.espmFiles), 43);
  p.SetUserActor(1, 0xff000001);
  auto& newcomer = world.GetFormAt<MpActor>(0xff000001);
  MpObjectReference::Subscribe(&source, &newcomer);
  stop(first);
  stop(first);
  stop(-1);
  p.Tick();
  std::vector<nlohmann::json> calls;
  for (const auto& message : p.Messages()) {
    if (message.j["t"] == MsgType::SpSnippet && message.j["class"] == "Sound") {
      CHECK(message.userId == 0);
      calls.push_back(message.j);
    }
  }
  REQUIRE(calls.size() == 3);
  CHECK(calls[0]["function"] == "play");
  CHECK(calls[0]["arguments"][1] == first);
  CHECK(calls[1]["arguments"][1] == second);
  CHECK(calls[2]["function"] == "stopInstance");
  CHECK(calls[2]["selfId"] == 0);
  CHECK(calls[2]["arguments"][0] == first);
  p.DestroyActor(0xff000001);
  DoDisconnect(p, 1);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

// THORNSWOOD (Thornswood #8190). No one else should get a shake meant
// for the person loading the object. The script need not wait for a reply.
TEST_CASE("The player loading a reference receives its camera shake",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    "CritterSpawn",
    PexBuilder("CritterSpawn", "ObjectReference")
      .Function({ "OnLoad",
                  {},
                  {},
                  { CallStatic("Game", "ShakeCamera", "::NoneVar",
                               { Id("self"), Float(0.5f), Float(2.f) }),
                    Report("finished", Int(1)) } })
      .Build());
  Server server(scripts);
  auto& p = *server.partOne;
  auto& spawner = server.World().GetFormAt<MpObjectReference>(0x77d2f);
  std::vector<VarValue> args{ VarValue::None(), VarValue(0.5f), VarValue(2.f) };
  CHECK(server.World().GetPapyrusVm().CallStatic("Game", "ShakeCamera", args) ==
        VarValue::None());
  DoConnect(p, 0);
  p.CreateActor(0xff000000, spawner.GetPos(), 0.f,
                spawner.GetCellOrWorld().ToFormId(server.World().espmFiles), 42);
  auto& visitor = server.World().GetFormAt<MpActor>(0xff000000);
  p.SetUserActor(0, visitor.GetFormId());
  p.Messages().clear();
  MpObjectReference::Subscribe(&spawner, &visitor);
  p.Tick();
  CHECK(server.Reported("finished").size() == 1);
  int sent = 0;
  for (const auto& message : p.Messages()) {
    if (message.j["t"] == MsgType::SpSnippet &&
        message.j["function"] == "ShakeCamera") {
      ++sent;
      CHECK(message.userId == 0);
      CHECK(message.j["class"] == "Game");
      CHECK(message.j["snippetIdx"] == 0xffffffffu);
      REQUIRE(message.j["arguments"].size() == 3);
      CHECK(message.j["arguments"][0]["formId"] == spawner.GetFormId());
      CHECK(message.j["arguments"][1] == 0.5);
      CHECK(message.j["arguments"][2] == 2);
    }
  }
  CHECK(sent == 1);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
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
  // its scripts take back what they held without OnInit (Thornswood #8402),
  // and stage 10's fragment, which ran before the restart, does not run
  // again.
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
    // reported it. Its scripts and its alias's ran before the restart, so
    // they take back what they held and get no OnInit again (Thornswood
    // #8402).
    REQUIRE(InitsOf(server, *quest) == 0);
    auto aliasInits = server.Reported("alias init");
    REQUIRE(std::count_if(aliasInits.begin(), aliasInits.end(), [&](auto& v) {
              return FormIdOf(v) == kCritterSpawner;
            }) == 0);
    REQUIRE(server.Reported("fragment stage").empty());
    REQUIRE_FALSE(quest->SetStage(10, nullptr));

    // Stopped now, by a script.
    quest->Stop();
    StopWorld(*server.partOne);
  }

  // The stop saved the quests that ran, and none that is still as its
  // record makes it: each quest in the plugins has an object by now
  // (Thornswood #8402).
  {
    size_t ran = 0;
    std::vector<std::string> untouched;
    FileDatabase(folder.root.string(), spdlog::default_logger())
      .Iterate(
        [&](const MpChangeForm& saved) {
          if (!saved.quest) {
            return;
          }
          if (*saved.quest == QuestState()) {
            untouched.push_back(saved.formDesc.ToString());
          } else {
            ++ran;
          }
        },
        std::nullopt);
    REQUIRE(ran > 0);
    REQUIRE(untouched == std::vector<std::string>());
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

namespace server_scripts_test {

// What a script reported under tag, each report followed by one under
// tag + " by" naming who reported it, kept for the reports by that one.
std::vector<int32_t> CountsBy(const Server& server, const std::string& tag,
                              const std::function<bool(const VarValue&)>& by)
{
  std::vector<int32_t> res;
  const auto& hits = *server.hits;
  for (size_t i = 0; i + 1 < hits.size(); ++i) {
    if (hits[i].tag == tag && hits[i + 1].tag == tag + " by" &&
        by(hits[i + 1].value)) {
      res.push_back(static_cast<int32_t>(hits[i].value));
    }
  }
  return res;
}

size_t ReportsBy(const Server& server, const std::string& tag,
                 const std::function<bool(const VarValue&)>& by)
{
  size_t n = 0;
  for (auto& value : server.Reported(tag)) {
    n += by(value) ? 1 : 0;
  }
  return n;
}

// The gate stop quest's scripts and a critter spawner's, each counting
// what reaches it in a variable of its own, and the quest's and the
// spawner's waiting a second for an update from their OnInit.
std::shared_ptr<MemoryScriptStorage> CountingScripts()
{
  auto scripts = GateStopScripts();
  auto count = [](const std::string& tag) {
    return std::vector<PexInstruction>{ IAdd("count", Id("count"), Int(1)),
                                        Report(tag, Id("count")),
                                        Report(tag + " by", Id("self")) };
  };
  auto updateInOneSecond =
    CallMethod("RegisterForSingleUpdate", "self", "::NoneVar", { Int(1) });
  scripts->Put(
    "WhiterunStableScene3Script",
    PexBuilder("WhiterunStableScene3Script", "Quest")
      .Variable("count", "Int")
      .Function({ "OnInit",
                  {},
                  {},
                  { Report("quest init", Id("self")), updateInOneSecond } })
      .Function({ "ThornswoodCount", {}, {}, count("quest count") })
      .Function({ "OnUpdate", {}, {}, { Report("quest update", Id("self")) } })
      .Build());
  scripts->Put(
    "defaultsetstagealiasscript",
    PexBuilder("defaultsetstagealiasscript", "ReferenceAlias")
      .Variable("count", "Int")
      .Function({ "OnInit", {}, {}, { Report("alias init", Id("self")) } })
      .Function({ "OnActivate",
                  { { "akActionRef", "ObjectReference" } },
                  {},
                  count("alias count") })
      .Function({ "OnUpdate", {}, {}, count("alias count") })
      .Build());
  scripts->Put(
    "CritterSpawn",
    PexBuilder("CritterSpawn", "ObjectReference")
      .Variable("count", "Int")
      .Function({ "OnInit",
                  {},
                  {},
                  { Report("ref init", Id("self")), updateInOneSecond } })
      .Function({ "OnActivate",
                  { { "akActionRef", "ObjectReference" } },
                  {},
                  count("ref count") })
      .Function({ "OnUpdate", {}, {}, { Report("ref update", Id("self")) } })
      .Build());
  return scripts;
}

}

TEST_CASE("A script's variables and its single update survive a restart, "
          "with no second OnInit",
          "[Papyrus][espm][save]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kGateStop = 0xd1984; // DialogueWhiterunGuardGateStop
  constexpr uint32_t kInteriorGate = 0x1b1f3;
  constexpr uint32_t kCritterSpawner = 0x77d2f;
  WorldFolder folder;
  // Both servers' timers run on this clock, which only the test moves.
  auto clock = std::chrono::system_clock::now();

  auto isRef = [&](const VarValue& v) {
    return FormIdOf(v) == kCritterSpawner;
  };

  // Before the restart: each script counts to 2, and the quest's and the
  // spawner's wait on an update a second away, which has not come.
  {
    Server server(CountingScripts());
    server.World().SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);

    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->Start(nullptr));
    auto isQuest = [&](const VarValue& v) {
      return static_cast<IGameObject*>(v) == quest.get();
    };
    auto alias = quest->GetAlias(6);
    auto isAlias = [&](const VarValue& v) {
      return static_cast<IGameObject*>(v) == alias.get();
    };
    REQUIRE(ReportsBy(server, "quest init", isQuest) == 1);
    REQUIRE(ReportsBy(server, "alias init", isAlias) == 1);
    for (int i = 0; i < 2; ++i) {
      server.World().GetQuests().SendEvent(quest, "ThornswoodCount", {},
                                           nullptr);
    }
    REQUIRE(CountsBy(server, "quest count", isQuest) ==
            std::vector<int32_t>{ 1, 2 });

    auto& critters =
      server.World().GetFormAt<MpObjectReference>(kCritterSpawner);
    auto& visitor = server.AddPerson(critters, 0xff000000);
    MpObjectReference::Subscribe(&critters, &visitor);
    REQUIRE(ReportsBy(server, "ref init", isRef) == 1);
    VarValue visitorValue(visitor.ToGameObject());
    auto& gate = server.World().GetFormAt<MpObjectReference>(kInteriorGate);
    for (int i = 0; i < 2; ++i) {
      server.World().SendPapyrusEvent(&critters, "OnActivate", &visitorValue,
                                      1);
      server.World().SendPapyrusEvent(&gate, "OnActivate", &visitorValue, 1);
    }
    REQUIRE(CountsBy(server, "ref count", isRef) ==
            std::vector<int32_t>{ 1, 2 });
    REQUIRE(CountsBy(server, "alias count", isAlias) ==
            std::vector<int32_t>{ 1, 2 });

    server.World().Tick();
    REQUIRE(server.Reported("quest update").empty());
    REQUIRE(server.Reported("ref update").empty());
    StopWorld(*server.partOne);
  }

  // After it: no OnInit, each count goes on from 2, and the updates come
  // when their second is up, not before.
  {
    Server server(CountingScripts());
    server.World().SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    server.World().GetQuests().StartQuests();

    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->IsRunning());
    auto isQuest = [&](const VarValue& v) {
      return static_cast<IGameObject*>(v) == quest.get();
    };
    auto alias = quest->GetAlias(6);
    auto isAlias = [&](const VarValue& v) {
      return static_cast<IGameObject*>(v) == alias.get();
    };
    REQUIRE(ReportsBy(server, "quest init", isQuest) == 0);
    REQUIRE(ReportsBy(server, "alias init", isAlias) == 0);
    server.World().GetQuests().SendEvent(quest, "ThornswoodCount", {},
                                         nullptr);
    REQUIRE(CountsBy(server, "quest count", isQuest) ==
            std::vector<int32_t>{ 3 });

    auto& critters =
      server.World().GetFormAt<MpObjectReference>(kCritterSpawner);
    // The quests that started made references of their own, from ff000000
    // up, so the visitor takes the next free id.
    auto& visitor =
      server.AddPerson(critters, server.World().GenerateFormId());
    MpObjectReference::Subscribe(&critters, &visitor);
    REQUIRE(ReportsBy(server, "ref init", isRef) == 0);
    VarValue visitorValue(visitor.ToGameObject());
    auto& gate = server.World().GetFormAt<MpObjectReference>(kInteriorGate);
    server.World().SendPapyrusEvent(&critters, "OnActivate", &visitorValue, 1);
    server.World().SendPapyrusEvent(&gate, "OnActivate", &visitorValue, 1);
    REQUIRE(CountsBy(server, "ref count", isRef) == std::vector<int32_t>{ 3 });
    REQUIRE(CountsBy(server, "alias count", isAlias) ==
            std::vector<int32_t>{ 3 });

    server.World().Tick();
    REQUIRE(server.Reported("quest update").empty());
    REQUIRE(server.Reported("ref update").empty());
    clock += std::chrono::seconds(2);
    server.World().Tick();
    REQUIRE(ReportsBy(server, "quest update", isQuest) == 1);
    REQUIRE(ReportsBy(server, "ref update", isRef) == 1);
  }
}

// Thornswood #8402. Looking up a quest loads its saved state before its
// scripts resume. A shutdown in between must keep its aliases' timers.
TEST_CASE("An alias keeps its update across a second stop before resume",
          "[Papyrus][espm][save]")
{
  using namespace server_scripts_test;
  using namespace std::chrono_literals;
  constexpr uint32_t kGateStop = 0xd1984;
  const bool repeating = GENERATE(false, true);
  CAPTURE(repeating);
  WorldFolder folder;
  std::chrono::system_clock::time_point clock{ 1h };
  QuestState before;
  {
    Server server(CountingScripts());
    server.World().SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto& quests = server.World().GetQuests();
    auto quest = quests.Get(kGateStop);
    REQUIRE(quest->Start(nullptr));
    auto alias = quest->GetAlias(6);
    quests.SendEvent(alias, "OnActivate", { VarValue::None() }, nullptr);
    if (repeating) {
      quests.RegisterForUpdate(alias, 2.0);
    } else {
      quests.RegisterForSingleUpdate(alias, 2.0);
    }
    before = quest->GetState();
    REQUIRE(before.aliasScripts.size() == 1);
    REQUIRE(before.aliasScripts.front().second.updateDue != 0);
    StopWorld(*server.partOne);
  }

  clock += 1s;
  {
    Server server(CountingScripts());
    server.World().SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto quest = server.World().GetQuests().Get(kGateStop);
    REQUIRE(quest->IsRunning());
    CHECK(quest->GetState().aliasScripts == before.aliasScripts);
    StopWorld(*server.partOne);
  }

  Server server(CountingScripts());
  auto& world = server.World();
  world.SetTimerClock([&] { return clock; });
  auto storage = folder.Open();
  server.partOne->AttachSaveStorage(storage);
  auto quest = world.GetQuests().Get(kGateStop);
  quest->Resume();
  auto alias = quest->GetAlias(6);
  auto isAlias = [&](const VarValue& v) {
    return static_cast<IGameObject*>(v) == alias.get();
  };
  REQUIRE(ReportsBy(server, "alias init", isAlias) == 0);
  world.Tick();
  REQUIRE(CountsBy(server, "alias count", isAlias).empty());
  clock += 1s;
  world.Tick();
  std::vector<int32_t> counts{ 2 }; // The activation before both stops was 1.
  REQUIRE(CountsBy(server, "alias count", isAlias) == counts);
  clock += 2s;
  world.Tick();
  if (repeating) {
    counts.push_back(3);
    world.GetQuests().UnregisterForUpdate(alias.get());
  }
  REQUIRE(CountsBy(server, "alias count", isAlias) == counts);
  const auto after = quest->GetState();
  REQUIRE(after.aliasScripts.size() == 1);
  REQUIRE(after.aliasScripts.front().second.updateDue == 0);
  REQUIRE(after.aliasScripts.front().second.updateInterval == 0);
  clock += 2s;
  world.Tick();
  REQUIRE(CountsBy(server, "alias count", isAlias) == counts);
}

// Thornswood #8994. A lever remembered over a restart that it was pulled and
// stood unpulled in every game: the save kept its script and not its pose. And
// nothing ever put a dungeon's levers, pillars and gates back for the next
// group, which the game does as the cell resets.
TEST_CASE(
  "A thing a script moved stands so after a restart, until its room is "
  "put back",
  "[Papyrus][espm][save][8994]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kLever = 0xbc8b8;
  const auto leverScripts = [] {
    auto scripts = std::make_shared<MemoryScriptStorage>();
    scripts->Put(
      "NorLever01SCRIPT",
      PexBuilder("NorLever01SCRIPT", "ObjectReference")
        .Variable("pulls", "Int")
        .Function({ "OnInit", {}, {}, { Report("init", Int(1)) } })
        .Function({ "OnReset", {}, {}, { Report("reset", Int(1)) } })
        .Function({ "OnLoad", {}, {}, { Report("load", Int(1)) } })
        .Function(
          { "OnActivate",
            { { "who", "ObjectReference" } },
            { { "played", "Bool" } },
            { IAdd("pulls", Id("pulls"), Int(1)), Report("pulls", Id("pulls")),
              CallMethod("PlayAnimation", "self", "played",
                         { Str("FullPull") }),
              CallMethod("Disable", "self", "::NoneVar", { Int(0) }) } })
        .Build());
    return scripts;
  };
  const auto pull = [](Server& server, MpActor& visitor) {
    VarValue who(visitor.ToGameObject());
    auto& lever = server.World().GetFormAt<MpObjectReference>(kLever);
    lever.SendPapyrusEvent("OnActivate", &who, 1);
  };
  const auto lastPulls = [](const Server& server) {
    const auto pulls = server.Reported("pulls");
    return pulls.empty() ? 0 : static_cast<int32_t>(pulls.back());
  };
  WorldFolder folder;

  {
    Server server(leverScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto& lever = server.World().GetFormAt<MpObjectReference>(kLever);
    auto& visitor = server.AddPerson(lever, 0xff000000);
    pull(server, visitor);
    pull(server, visitor);
    REQUIRE(lastPulls(server) == 2);
    StopWorld(*server.partOne);
  }

  {
    Server server(leverScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto& lever = server.World().GetFormAt<MpObjectReference>(kLever);
    const auto room =
      lever.GetCellOrWorld().ToFormId(server.World().espmFiles);
    CHECK(lever.GetLastAnimation() == std::string("FullPull"));
    CHECK(lever.IsDisabled());

    // What the gamemode switches is its own to switch back.
    MpObjectReference* other = nullptr;
    const auto cell = lever.GetPos();
    for (auto ref : server.World().GetNeighborsByPosition(
           room, static_cast<int16_t>(cell.x / 4096),
           static_cast<int16_t>(cell.y / 4096))) {
      if (ref != &lever && !ref->AsActor() && !ref->IsDisabled()) {
        other = ref;
      }
    }
    REQUIRE(other);
    other->Disable();

    auto& visitor = server.AddPerson(lever, server.World().GenerateFormId());
    MpObjectReference::Subscribe(&lever, &visitor);
    pull(server, visitor);
    CHECK(lastPulls(server) == 3);
    CHECK_THROWS_WITH(server.World().PutRoomsBack({ room }),
                      "Somebody is near bc8b8, so its room is not put back");
    CHECK(lever.GetLastAnimation() == std::string("FullPull"));
    CHECK(server.Reported("reset").empty());

    MpObjectReference::Unsubscribe(&lever, &visitor);
    CHECK(server.World().PutRoomsBack({ room + 1 }) == 0);
    CHECK(server.World().PutRoomsBack({ room }) == 1);
    CHECK_FALSE(lever.GetLastAnimation().has_value());
    CHECK_FALSE(lever.IsDisabled());
    CHECK(other->IsDisabled());
    CHECK(server.Reported("init").size() == 1);
    CHECK(server.Reported("reset").size() == 1);

    // The next one to come finds it as the first did.
    const auto loads = server.Reported("load").size();
    MpObjectReference::Subscribe(&lever, &visitor);
    CHECK(server.Reported("load").size() == loads + 1);
    CHECK(server.Reported("init").size() == 1);
    pull(server, visitor);
    CHECK(lastPulls(server) == 1);
    StopWorld(*server.partOne);
  }

  // Saved as pulled once more, and put back before anybody came near it.
  {
    Server server(leverScripts());
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    const auto lookup = GetEspmLoader().GetBrowser().LookupById(kLever);
    REQUIRE(lookup.rec);
    REQUIRE(server.World().LookupFormByIdNoLoad(kLever) == nullptr);
    const auto* saved = server.World().FindDeferredChangeForm(kLever);
    REQUIRE(saved);
    CHECK(saved->lastAnimation == "FullPull");
    CHECK(saved->switchedByScript);
    const auto room =
      saved->worldOrCellDesc.ToFormId(server.World().espmFiles);
    CHECK(server.World().PutRoomsBack({ room }) >= 1);
    auto& lever = server.World().GetFormAt<MpObjectReference>(kLever);
    CHECK_FALSE(lever.GetLastAnimation().has_value());
    CHECK_FALSE(lever.IsDisabled());
    StopWorld(*server.partOne);
  }
}

// THORNSWOOD (Thornswood #10116). Yngol Barrow's helmet opens the way out only
// while the barrow's quest has not reached stage 50, so with the quest left
// where the first group took it, nobody after them got out that way. A
// dungeon's quest goes back with its rooms.
TEST_CASE("A dungeon's quest goes back with its rooms, over a restart too",
          "[Papyrus][espm][save][10116]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kAngarvunde = 0x7ede5;    // does not start by itself
  constexpr uint32_t kAngarvundeRoom = 0x152c1;
  constexpr uint32_t kYngvild = 0x7d8fb;       // starts with the game
  constexpr uint32_t kYngvildFirstRoom = 0x151f4;
  constexpr uint32_t kYngvildLastRoom = 0x227b9;
  constexpr int32_t kAngarvundeKey = 11;
  constexpr int32_t kYngvildKey = 4;
  constexpr uint32_t kMedresi = 0x3b5b8;       // the barrow's key is on her
  constexpr uint32_t kArondil = 0x37d81;       // and the ruin's on him
  const auto withNpcs = [](Server& server, WorldFolder& folder) {
    server.World().npcEnabled = true;
    server.World().npcAllowEssential = true;
    server.World().npcAllowCrimeFaction = true;
    server.partOne->AttachSaveStorage(folder.Open());
  };
  const auto isGone = [](Server& server, uint32_t id) {
    auto form = std::dynamic_pointer_cast<MpObjectReference>(
      server.World().LookupFormById(id));
    return !form || form->IsDeleted();
  };
  WorldFolder folder;
  uint32_t key = 0;
  uint32_t wizKey = 0;

  {
    Server server(std::make_shared<MemoryScriptStorage>());
    withNpcs(server, folder);
    auto& quests = server.World().GetQuests();
    auto barrow = quests.Get(kAngarvunde);
    REQUIRE_FALSE(barrow->IsStartGameEnabled());
    REQUIRE(barrow->Start(nullptr));
    key = barrow->GetAlias(kAngarvundeKey)->GetFilledId();
    REQUIRE(key >= 0xff000000);
    auto ruin = quests.Get(kYngvild);
    REQUIRE(ruin->IsStartGameEnabled());
    REQUIRE(ruin->Start(nullptr));
    wizKey = ruin->GetAlias(kYngvildKey)->GetFilledId();
    REQUIRE(wizKey >= 0xff000000);
    StopWorld(*server.partOne);
  }

  Server server(std::make_shared<MemoryScriptStorage>());
  withNpcs(server, folder);
  auto& world = server.World();
  auto& quests = world.GetQuests();
  quests.StartQuests();
  auto barrow = quests.Get(kAngarvunde);
  auto ruin = quests.Get(kYngvild);
  REQUIRE(barrow->IsRunning());
  REQUIRE(barrow->GetAlias(kAngarvundeKey)->GetFilledId() == key);
  REQUIRE(ruin->GetAlias(kYngvildKey)->GetFilledId() == wizKey);
  // The quests that started since made keys and books of their own, and took
  // neither key's id for one.
  REQUIRE(world.GetItemHolder(key) == kMedresi);
  REQUIRE(world.GetItemHolder(wizKey) == kArondil);
  REQUIRE_FALSE(isGone(server, key));
  REQUIRE_FALSE(isGone(server, wizKey));

  // Rooms put back alone leave the quests as they are, and what is no quest
  // changes nothing.
  world.PutRoomsBack({ kAngarvundeRoom });
  CHECK(barrow->IsRunning());
  CHECK_THROWS_WITH(
    world.PutRoomsBack({ kAngarvundeRoom }, { kAngarvunde, kAngarvundeRoom }),
    "152c1 is no quest, so no room is put back");
  CHECK(barrow->IsRunning());

  // The barrow's is as if it had never run, and the key it made is gone.
  world.PutRoomsBack({ kAngarvundeRoom }, { kAngarvunde });
  CHECK_FALSE(barrow->IsRunning());
  CHECK(barrow->GetState() == QuestState());
  CHECK(isGone(server, key));
  CHECK_FALSE(world.GetItemHolder(key));
  REQUIRE(barrow->Start(nullptr));
  const uint32_t secondKey = barrow->GetAlias(kAngarvundeKey)->GetFilledId();
  CHECK(secondKey >= 0xff000000);
  CHECK(secondKey != key);

  // Somebody carries the ruin's key, so it stays theirs. The quest starts
  // with the game, so it starts again and makes the next one.
  const auto holderId = world.GetItemHolder(wizKey);
  REQUIRE(holderId);
  REQUIRE(*holderId);
  auto& holder = world.GetFormAt<MpObjectReference>(*holderId);
  auto& person = server.AddPerson(holder, 0xff0ffff0);
  auto held = std::find_if(
    holder.GetInventory().entries.begin(), holder.GetInventory().entries.end(),
    [&](const Inventory::Entry& entry) { return entry.reference == wizKey; });
  REQUIRE(held != holder.GetInventory().entries.end());
  holder.RemoveItems({ Inventory::Entry(*held) }, &person);
  REQUIRE(world.GetItemHolder(wizKey) == person.GetFormId());
  world.PutRoomsBack({ kYngvildFirstRoom, kYngvildLastRoom }, { kYngvild });
  CHECK(ruin->IsRunning());
  CHECK_FALSE(isGone(server, wizKey));
  CHECK(world.GetItemHolder(wizKey) == person.GetFormId());
  const uint32_t nextKey = ruin->GetAlias(kYngvildKey)->GetFilledId();
  CHECK(nextKey >= 0xff000000);
  CHECK(nextKey != wizKey);
  StopWorld(*server.partOne);
}

// THORNSWOOD (Thornswood #10116). ONCE, and out with LetGoOfReusedItemIds in
// the next release: a server that let go of the key gave its id to a person.
TEST_CASE("A person whose id was a quest's key is not taken for the key",
          "[Papyrus][espm][save][10116]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kAngarvunde = 0x7ede5;
  constexpr uint32_t kAngarvundeRoom = 0x152c1;
  constexpr uint32_t kMedresi = 0x3b5b8;
  constexpr int32_t kAngarvundeKey = 11;
  WorldFolder folder;
  uint32_t key = 0;
  const auto withNpcs = [&](Server& server) {
    server.World().npcEnabled = true;
    server.World().npcAllowEssential = true;
    server.World().npcAllowCrimeFaction = true;
    server.partOne->AttachSaveStorage(folder.Open());
  };
  {
    Server server(std::make_shared<MemoryScriptStorage>());
    withNpcs(server);
    auto barrow = server.World().GetQuests().Get(kAngarvunde);
    REQUIRE(barrow->Start(nullptr));
    key = barrow->GetAlias(kAngarvundeKey)->GetFilledId();
    REQUIRE(server.World().GetItemHolder(key) == kMedresi);
    StopWorld(*server.partOne);
  }
  {
    MpChangeForm person;
    person.recType = MpChangeForm::ACHR;
    person.formDesc = FormDesc(key - 0xff000000, "");
    person.baseDesc = FormDesc(0x7, "Skyrim.esm");
    person.worldOrCellDesc = FormDesc(kAngarvundeRoom, "Skyrim.esm");
    person.profileId = 7;
    FileDatabase(folder.root.string(), spdlog::default_logger())
      .Upsert({ person });
  }

  Server server(std::make_shared<MemoryScriptStorage>());
  withNpcs(server);
  auto& world = server.World();
  auto& quests = world.GetQuests();
  auto barrow = quests.Get(kAngarvunde);
  CHECK(barrow->GetAlias(kAngarvundeKey)->GetFilledId() == 0);
  CHECK_FALSE(world.GetItemHolder(key));
  auto& medresi = world.GetFormAt<MpObjectReference>(kMedresi);
  CHECK(medresi.GetInventory().References().empty());
  CHECK(medresi.GetInventory().GetItemCount(0x8715f) == 1);

  world.PutRoomsBack({ kAngarvundeRoom }, { kAngarvunde });
  auto& person = world.GetFormAt<MpActor>(key);
  CHECK_FALSE(person.IsDeleted());
  CHECK(person.GetProfileId() == 7);
  StopWorld(*server.partOne);
}

// Thornswood #10228. The dev server crashed as somebody began in Windhelm:
// Fish.esm's critter spawner sets fMaxPlayerDistance, which CritterSpawn, the
// script it extends, declares, and reads it back when it loads.
namespace server_scripts_test {

struct ScriptedObject : IGameObject
{
  const char* GetParentNativeScript() override { return "ObjectReference"; }

  const std::vector<std::shared_ptr<ActivePexInstance>>&
  ListActivePexInstances() const override
  {
    return scripts;
  }

  void AddScript(std::shared_ptr<ActivePexInstance> script) noexcept override
  {
    scripts.push_back(script);
  }

  std::vector<std::shared_ptr<ActivePexInstance>> scripts;
};

}

// THORNSWOOD (Thornswood #10229). The same fish spawner can run for
// two people. Its Player property must follow each call, including when
// the compiler reads its backing variable directly.
TEST_CASE("A script's player property follows the running event",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("Form", PexBuilder("Form", "").Build());
  scripts->Put("ObjectReference",
               PexBuilder("ObjectReference", "Form").Build());
  scripts->Put(
    "ThornswoodPlayerProbe",
    PexBuilder("ThornswoodPlayerProbe", "ObjectReference")
      .Property("Visitor", "Actor")
      .Function({ "OnLoad",
                  {},
                  { { "who", "Actor" }, { "same", "Bool" } },
                  { Report("direct", Id("::Visitor_var")),
                    CallStatic("Game", "GetPlayer", "who"),
                    { 0x0f, { Id("same"), Id("::Visitor_var"), Id("who") } },
                    Report("matches", Id("same")),
                    PropGet("Visitor", "self", "who"),
                    Report("property", Id("who")) } })
      .Function({ "OnReset", {}, {}, { Assign("::Visitor_var", PexValue{}) } })
      .Function({ "OnTriggerEnter",
                  { { "incoming", "ObjectReference" } },
                  {},
                  { Report("trigger", Id("::Visitor_var")) } })
      .Build());

  scripts->Put("ThornswoodPlayerReader",
               PexBuilder("ThornswoodPlayerReader", "ObjectReference")
                 .Function({ "OnLoad",
                             { { "other", "ObjectReference" } },
                             { { "value", "Actor" } },
                             { PropGet("Visitor", "other", "value"),
                               Report("other", Id("value")) } })
                 .Build());
  Server server(scripts);
  auto& world = server.World();
  const auto& browser = world.GetEspm().GetBrowser();
  auto& spawn = world.GetFormAt<MpObjectReference>(0x77d2f);
  auto& first = server.AddPerson(spawn, 0xff000000);
  auto& second = server.AddPerson(spawn, 0xff000001);
  espm::Script record;
  record.scriptName = "ThornswoodPlayerProbe";
  record.properties.insert(espm::Property::Object("Visitor", 0x14));
  std::shared_ptr<ScriptedObject> object;
  std::shared_ptr<ScriptVariablesHolder> holder;
  auto attach = [&](const SavedScript* saved) {
    holder = std::make_shared<ScriptVariablesHolder>(
      record, browser.LookupById(0x77d2f), &browser, &world.GetEspmCache(),
      &world);
    if (saved) {
      holder->SetSaved(*saved);
    }
    object = std::make_shared<ScriptedObject>();
    world.GetPapyrusVm().AddObject(object,
                                  { { "ThornswoodPlayerProbe", holder } });
  };
  attach(nullptr);
  // Read the same auto property from another script's event.
  auto reader = std::make_shared<ScriptedObject>();
  auto vars = std::make_shared<ScriptVariablesHolder>(
    "ThornswoodPlayerReader", espm::LookupResult(), espm::LookupResult(),
    nullptr, nullptr, &world);
  world.GetPapyrusVm().AddObject(reader,
                                 { { "ThornswoodPlayerReader", vars } });
  auto check = [&](MpActor* visitor, uint32_t expected) {
    server.hits->clear();
    world.SendScriptObjectEvent(object, "OnLoad", {}, &spawn, visitor);
    CHECK(FormIdOf(server.Reported("direct").at(0)) == expected);
    CHECK(FormIdOf(server.Reported("property").at(0)) == expected);
    const bool same = static_cast<bool>(server.Reported("matches").at(0));
    CHECK(same == (visitor == nullptr || expected != 0));
    world.SendScriptObjectEvent(reader, "OnLoad", { VarValue(object) }, &spawn,
                                visitor);
    CHECK(FormIdOf(server.Reported("other").at(0)) == expected);
  };
  check(&first, first.GetFormId());
  check(&second, second.GetFormId());
  check(nullptr, 0);
  check(&first, first.GetFormId());
  // A trap still hears about an NPC without calling that NPC the player.
  world.AddForm(std::make_unique<MpActor>(
                  LocationalData{ spawn.GetPos(), NiPoint3(),
                                  spawn.GetCellOrWorld() },
                  FormCallbacks::DoNothing()),
                0xff000002);
  auto& npc = world.GetFormAt<MpActor>(0xff000002);
  server.hits->clear();
  world.SendScriptObjectEvent(object, "OnTriggerEnter", { VarValue(npc.ToGameObject()) },
                              &spawn, nullptr);
  CHECK(FormIdOf(server.Reported("trigger").at(0)) == 0);
  auto saved = holder->GetSaved();
  REQUIRE(saved);
  auto variable = [](const SavedScript& saved) {
    for (const auto& pair : saved.variables) {
      if (pair.first == "::Visitor_var") {
        return pair.second;
      }
    }
    return std::string("missing");
  };
  CHECK(variable(*saved) == R"({"player":true})");
  attach(&*saved);
  check(&second, second.GetFormId());
  SavedScript old;
  old.name = record.scriptName;
  old.variables = { { "::Visitor_var", "null" } };
  attach(&old);
  check(&first, first.GetFormId());
  world.SendScriptObjectEvent(object, "OnReset", {}, &spawn, &first);
  check(&second, 0);
  saved = holder->GetSaved();
  REQUIRE(saved);
  CHECK(variable(*saved) == R"({"player":false})");
  attach(&*saved);
  check(&first, 0);
}

// Thornswood #10118. The hunter has an ambush script and a separate
// effects script. Each owns a copy of the compiler's GoToState. The
// effects script must change its own state before calling its event again.
TEST_CASE("Two scripts on an actor change their own states",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("ObjectReference", PexBuilder("ObjectReference", "").Build());
  for (const std::string name : { "Ambush", "Effects" }) {
    scripts->Put(
      name,
      PexBuilder(name, "ObjectReference")
        .Function({ "GotoState",
                    { { "newState", "String" } },
                    {},
                    { Assign("::State", Id("newState")) } })
        .Function({ "OnLoad",
                    {},
                    {},
                    { CallMethod("GotoState", "self", "::NoneVar",
                                 { Str(name) }) } })
        .Build());
  }
  Server server(scripts);
  auto& vm = server.World().GetPapyrusVm();
  auto object = std::make_shared<ScriptedObject>();
  auto vars = [&](const char* name) {
    return std::make_shared<ScriptVariablesHolder>(
      name, espm::LookupResult(), espm::LookupResult(), nullptr, nullptr,
      &server.World());
  };
  vm.AddObject(object,
               { { "Ambush", vars("Ambush") }, { "Effects", vars("Effects") } });
  vm.SendEvent(object, "OnLoad", {});
  REQUIRE(object->scripts.size() == 2);
  CHECK(object->scripts[0]->GetActiveStateName() == "Ambush");
  CHECK(object->scripts[1]->GetActiveStateName() == "Effects");
}

TEST_CASE("A script reads and writes the variables of the script it extends, "
          "and keeps its own of the same name apart, over a restart too",
          "[Papyrus][espm][save]")
{
  using namespace server_scripts_test;
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("Form", PexBuilder("Form", "").Build());
  scripts->Put("ObjectReference",
               PexBuilder("ObjectReference", "Form").Build());
  scripts->Put("ThornswoodSpawner",
               PexBuilder("ThornswoodSpawner", "ObjectReference")
                 .Variable("::Range_var", "Float")
                 .Property("Limit", "Int")
                 .Variable("::Count_var", "Int")
                 .Variable("working", "Int")
                 .Function({ "Work",
                             {},
                             {},
                             { IAdd("working", Id("working"), Int(10)),
                               Report("base working", Id("working")) } })
                 .Build());
  scripts->Put(
    "ThornswoodFishSpawner",
    PexBuilder("ThornswoodFishSpawner", "ThornswoodSpawner")
      .Variable("working", "Int")
      .Function({ "OnInit", {}, {}, { Assign("::Range_var", Float(2000.f)) } })
      .Function({ "OnLoad",
                  {},
                  { { "limit", "Int" } },
                  { Report("range", Id("::Range_var")),
                    Report("limit", Id("::Limit_var")),
                    PropGet("limit", "self", "limit"),
                    Report("read limit", Id("limit")),
                    PropSet("Limit", "self", Int(4)),
                    Report("set limit", Id("::Limit_var")),
                    IAdd("::Count_var", Id("::Count_var"), Int(1)),
                    Report("count", Id("::Count_var")),
                    IAdd("working", Id("working"), Int(1)),
                    Report("own working", Id("working")),
                    CallMethod("Work", "self", "::NoneVar") } })
      .Build());

  Server server(scripts);
  auto& worldState = server.World();
  auto& vm = worldState.GetPapyrusVm();
  auto& hits = *server.hits;
  auto counts = [&](const std::string& tag) {
    std::vector<int32_t> res;
    for (auto& hit : hits) {
      if (hit.tag == tag) {
        REQUIRE(hit.value.GetType() == VarValue::kType_Integer);
        res.push_back(static_cast<int32_t>(hit.value));
      }
    }
    return res;
  };
  auto requireRange = [&] {
    auto it = std::find_if(hits.begin(), hits.end(),
                           [](auto& hit) { return hit.tag == "range"; });
    REQUIRE(it != hits.end());
    REQUIRE(it->value.GetType() == VarValue::kType_Float);
    REQUIRE(static_cast<double>(it->value) == 2000.0);
  };

  // The record lists the inherited property under the object's own script.
  espm::Script record;
  record.scriptName = "ThornswoodFishSpawner";
  record.properties.insert(espm::Property::Int("Limit", 3));
  auto attach = [&](const std::shared_ptr<ScriptedObject>& object) {
    auto holder = std::make_shared<ScriptVariablesHolder>(
      record, espm::LookupResult(), nullptr, nullptr, &worldState);
    return std::pair(holder, [&vm, object, holder] {
      vm.AddObject(object, { { "ThornswoodFishSpawner", holder } });
    });
  };

  auto object = std::make_shared<ScriptedObject>();
  auto [holder, add] = attach(object);
  add();
  vm.SendEvent(object, "OnInit", {});
  vm.SendEvent(object, "OnLoad", {});
  vm.SendEvent(object, "OnLoad", {});
  requireRange();
  REQUIRE(counts("limit") == std::vector<int32_t>{ 3, 4 });
  REQUIRE(counts("read limit") == std::vector<int32_t>{ 3, 4 });
  REQUIRE(counts("set limit") == std::vector<int32_t>{ 4, 4 });
  REQUIRE(counts("count") == std::vector<int32_t>{ 1, 2 });
  REQUIRE(counts("own working") == std::vector<int32_t>{ 1, 2 });
  REQUIRE(counts("base working") == std::vector<int32_t>{ 10, 20 });

  auto saved = holder->GetSaved();
  REQUIRE(saved);
  hits.clear();
  auto restarted = std::make_shared<ScriptedObject>();
  auto [restartedHolder, addRestarted] = attach(restarted);
  restartedHolder->SetSaved(*saved);
  addRestarted();
  vm.SendEvent(restarted, "OnLoad", {});
  requireRange();
  REQUIRE(counts("limit") == std::vector<int32_t>{ 4 });
  REQUIRE(counts("count") == std::vector<int32_t>{ 3 });
  REQUIRE(counts("own working") == std::vector<int32_t>{ 3 });
  REQUIRE(counts("base working") == std::vector<int32_t>{ 30 });
}

TEST_CASE("An event goes to the script's state, then its empty state, then "
          "the script it extends (Thornswood #10231)",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  auto handler = [](const std::string& name, const std::string& tag) {
    return PexFunction{ name, {}, {}, { Report(tag, Int(1)) } };
  };
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put("Form", PexBuilder("Form", "").Build());
  scripts->Put("ObjectReference",
               PexBuilder("ObjectReference", "Form").Build());
  scripts->Put("ThornswoodTriggerBase",
               PexBuilder("ThornswoodTriggerBase", "ObjectReference")
                 .Function(handler("OnTriggerEnter", "base enter"))
                 .Function(handler("OnLoad", "base load"))
                 .Build());
  scripts->Put(
    "ThornswoodTrap",
    PexBuilder("ThornswoodTrap", "ThornswoodTriggerBase")
      .AutoState("Armed")
      .Function(handler("OnActivate", "idle activate"))
      .Function(handler("OnUpdate", "own update"))
      .StateFunction("Armed", handler("OnActivate", "armed activate"))
      .StateFunction("Armed", handler("OnLoad", "armed load"))
      .Build());

  Server server(scripts);
  auto& worldState = server.World();
  auto& vm = worldState.GetPapyrusVm();
  auto& hits = *server.hits;
  espm::Script record;
  record.scriptName = "ThornswoodTrap";
  auto holder = std::make_shared<ScriptVariablesHolder>(
    record, espm::LookupResult(), nullptr, nullptr, &worldState);
  auto object = std::make_shared<ScriptedObject>();
  vm.AddObject(object, { { "ThornswoodTrap", holder } });

  auto heard = [&](const char* eventName) {
    hits.clear();
    vm.SendEvent(object, eventName, {});
    std::vector<std::string> res;
    for (auto& hit : hits) {
      res.push_back(hit.tag);
    }
    return res;
  };

  // The state it is in comes first, and only one part hears the event.
  REQUIRE(heard("OnActivate") == std::vector<std::string>{ "armed activate" });
  // The state has none: the script's empty state hears it.
  REQUIRE(heard("OnUpdate") == std::vector<std::string>{ "own update" });
  // The script has none: the script it extends hears it.
  REQUIRE(heard("OnTriggerEnter") == std::vector<std::string>{ "base enter" });
  // The script's own part hides the one of the script it extends.
  REQUIRE(heard("OnLoad") == std::vector<std::string>{ "armed load" });
  // Nobody handles it: nothing runs.
  REQUIRE(heard("OnHit").empty());
}

TEST_CASE("A script object's saved state is written and read back whole",
          "[save]")
{
  SavedScripts saved;
  saved.updateDue = 1767225600123;
  SavedScript script;
  script.name = "CritterSpawn";
  script.state = "Waiting";
  script.variables = { { "::Count_var", R"({"i":3})" },
                       { "target", R"({"form":"77d2f:Skyrim.esm"})" },
                       { "words", R"({"array":12,"items":[{"s":"a"}]})" } };
  saved.scripts = { script };

  // A reference's.
  MpChangeForm reference;
  reference.formDesc = FormDesc(0x77d2f, "Skyrim.esm");
  reference.scripts = saved;
  auto json = MpChangeForm::ToJson(reference).dump();
  simdjson::dom::parser parser;
  auto element = parser.parse(json).value();
  auto read = MpChangeForm::JsonToChangeForm(element);
  REQUIRE(read.scripts == saved);
  REQUIRE(read == reference);

  // A quest's own and its alias's.
  MpChangeForm quest;
  quest.recType = MpChangeForm::QUST;
  quest.formDesc = FormDesc(0xd1984, "Skyrim.esm");
  quest.baseDesc = quest.formDesc;
  QuestState state;
  state.running = true;
  state.scripts = saved;
  SavedScripts aliasSaved;
  aliasSaved.scripts = { script };
  aliasSaved.updateDue = 1767225600123;
  aliasSaved.updateInterval = 2500;
  state.aliasScripts = { { 6, aliasSaved } };
  quest.quest = state;
  json = MpChangeForm::ToJson(quest).dump();
  element = parser.parse(json).value();
  read = MpChangeForm::JsonToChangeForm(element);
  REQUIRE(read.quest == quest.quest);
  REQUIRE(read == quest);

  // Nothing saved writes nothing.
  MpChangeForm plain;
  plain.formDesc = FormDesc(0x77d2f, "Skyrim.esm");
  json = MpChangeForm::ToJson(plain).dump();
  REQUIRE(nlohmann::json::parse(json).count("scripts") == 0);
  element = parser.parse(json).value();
  REQUIRE_FALSE(MpChangeForm::JsonToChangeForm(element).scripts.has_value());
}

// THORNSWOOD (Thornswood #9664). RegisterForUpdate, which repeats, on each of
// the four kinds of script object.
namespace server_scripts_test {

// The gate stop quest's own script and its alias's, a critter spawner's and a
// drink's effect's, each asking for an update every two seconds as it starts
// and stopping them on ThornswoodStop.
std::shared_ptr<MemoryScriptStorage> RepeatingScripts()
{
  auto scripts = GateStopScripts();
  auto put = [&](const std::string& name, const std::string& parent,
                 const std::string& tag, const PexFunction& start) {
    scripts->Put(
      name,
      PexBuilder(name, parent)
        .Function(start)
        .Function({ "ThornswoodStop",
                    {},
                    {},
                    { CallMethod("UnregisterForUpdate", "self",
                                 "::NoneVar") } })
        .Function({ "ThornswoodOnce",
                    {},
                    {},
                    { CallMethod("RegisterForSingleUpdate", "self",
                                 "::NoneVar", { Int(1) }) } })
        .Function({ "OnUpdate", {}, {}, { Report(tag, Id("self")) } })
        .Build());
  };
  const std::vector<PexInstruction> everyTwo{ CallMethod(
    "RegisterForUpdate", "self", "::NoneVar", { Int(2) }) };
  put("WhiterunStableScene3Script", "Quest", "quest update",
      { "OnInit", {}, {}, everyTwo });
  put("defaultsetstagealiasscript", "ReferenceAlias", "alias update",
      { "OnInit", {}, {}, everyTwo });
  put("CritterSpawn", "ObjectReference", "ref update",
      { "OnInit", {}, {}, everyTwo });
  put("MagicImodOnPlayerHitScript", "ActiveMagicEffect", "effect update",
      { "OnEffectStart",
        { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
        {},
        everyTwo });
  return scripts;
}

}

TEST_CASE("RegisterForUpdate repeats until it is stopped, on every kind of "
          "script object, and goes on after a restart",
          "[Papyrus][espm][save]")
{
  using namespace server_scripts_test;
  using namespace std::chrono_literals;
  constexpr uint32_t kGateStop = 0xd1984; // DialogueWhiterunGuardGateStop
  constexpr uint32_t kCritterSpawner = 0x77d2f;
  constexpr uint32_t kAlchDamageHealth = 0x3eb42;
  WorldFolder folder;
  auto clock = std::chrono::system_clock::now();
  // How many updates each kind has had, on this server.
  auto counts = [&](const Server& server) {
    auto quest = server.partOne->worldState.GetQuests().Get(kGateStop);
    auto alias = quest->GetAlias(6);
    return std::array<size_t, 4>{
      ReportsBy(server, "quest update",
                [&](const VarValue& v) {
                  return static_cast<IGameObject*>(v) == quest.get();
                }),
      ReportsBy(server, "alias update",
                [&](const VarValue& v) {
                  return static_cast<IGameObject*>(v) == alias.get();
                }),
      ReportsBy(server, "ref update",
                [&](const VarValue& v) {
                  return FormIdOf(v) == kCritterSpawner;
                }),
      server.Reported("effect update").size()
    };
  };
  using Counts = std::array<size_t, 4>;

  {
    Server server(RepeatingScripts());
    auto& world = server.World();
    world.SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    auto quest = world.GetQuests().Get(kGateStop);
    REQUIRE(quest->Start(nullptr));
    auto& critters = world.GetFormAt<MpObjectReference>(kCritterSpawner);
    auto& visitor = server.AddPerson(critters, 0xff000000);
    MpObjectReference::Subscribe(&critters, &visitor);
    std::vector<espm::Effects::Effect> effects(1);
    effects[0].effectId = kAlchDamageHealth;
    effects[0].duration = 9;
    visitor.ApplyMagicEffects(effects);

    // One each time two seconds are up, and none between.
    world.Tick();
    REQUIRE(counts(server) == Counts{});
    clock += 1s;
    world.Tick();
    REQUIRE(counts(server) == Counts{});
    for (size_t i = 1; i <= 3; ++i) {
      clock += i == 1 ? 1s : 2s;
      world.Tick();
      REQUIRE(counts(server) == Counts{ i, i, i, i });
      world.Tick();
      REQUIRE(counts(server) == Counts{ i, i, i, i });
    }

    // The effect ends at nine seconds and takes its updates with it. A
    // server that stood still for two of the others' sends one, and the next
    // comes when it would have.
    clock += 2s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 4, 4, 4, 4 });
    clock += 1s;
    world.Tick();
    clock += 3500ms;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 5, 5, 5, 4 });
    clock += 1500ms;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 6, 6, 6, 4 });
    StopWorld(*server.partOne);
  }

  // Three seconds down, past the time of one: the next comes on the same
  // beat.
  clock += 3s;
  {
    Server server(RepeatingScripts());
    auto& world = server.World();
    world.SetTimerClock([&] { return clock; });
    auto storage = folder.Open();
    server.partOne->AttachSaveStorage(storage);
    world.GetQuests().StartQuests();
    auto quest = world.GetQuests().Get(kGateStop);
    auto alias = quest->GetAlias(6);
    auto& critters = world.GetFormAt<MpObjectReference>(kCritterSpawner);
    world.Tick();
    REQUIRE(counts(server) == Counts{});
    clock += 1s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 1, 1, 1, 0 });
    clock += 2s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 2, 2, 2, 0 });

    // A single one takes the place of the repeating one.
    critters.SendPapyrusEvent("ThornswoodOnce");
    world.GetQuests().SendEvent(alias, "ThornswoodOnce", {}, nullptr);
    clock += 1s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 2, 3, 3, 0 });
    clock += 1s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 3, 3, 3, 0 });
    clock += 10s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 4, 3, 3, 0 });

    // And UnregisterForUpdate stops it, in what is saved as well.
    REQUIRE(quest->GetState().scripts->updateInterval == 2000);
    world.GetQuests().SendEvent(quest, "ThornswoodStop", {}, nullptr);
    REQUIRE(quest->GetState().scripts->updateDue == 0);
    REQUIRE(quest->GetState().scripts->updateInterval == 0);
    critters.RegisterForUpdate(2.0);
    REQUIRE(critters.GetChangeForm().scripts->updateInterval == 2000);
    critters.SendPapyrusEvent("ThornswoodStop");
    REQUIRE((!critters.GetChangeForm().scripts ||
             critters.GetChangeForm().scripts->updateDue == 0));
    clock += 10s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 4, 3, 3, 0 });

    // A quest that stops waits on nothing, nor do its aliases.
    world.GetQuests().RegisterForUpdate(quest, 2.0);
    world.GetQuests().RegisterForUpdate(alias, 2.0);
    quest->Stop();
    clock += 10s;
    world.Tick();
    REQUIRE(counts(server) == Counts{ 4, 3, 3, 0 });
  }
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

// Thornswood #10115. Exercise the same native lookup a script uses. Writing
// to ScriptAddedForms directly misses a disagreement about the list class.
TEST_CASE("AddForm reaches the list through the script VM",
          "[Papyrus][ScriptAddedForms][espm]")
{
  // Exercise the game's class names and the server's embedded type stubs.
  const bool embedded = GENERATE(false, true);
  CAPTURE(embedded);
  PartOne server;
  auto& world = server.worldState;
  if (embedded) {
    world.AttachScriptStorage(std::make_shared<AssetsScriptStorage>());
  } else {
    world.AttachScriptStorage(
      std::make_shared<DirectoryScriptStorage>(TEST_PEX_DIR));
  }
  server.AttachEspm(&GetEspmLoader());
  auto& vm = world.GetPapyrusVm();
  auto form = [&](int32_t id) {
    std::vector<VarValue> args{ VarValue(id) };
    return vm.CallStatic("Game", "GetFormEx", args);
  };
  auto call = [&](const VarValue& list, const char* name,
                  std::vector<VarValue> args) {
    return vm.CallMethod(static_cast<IGameObject*>(list), name, args);
  };

  SECTION("A horse list takes an actor and defaults to one")
  {
    constexpr int32_t kList = 0x68d6f, kHorse = 0x68d6e;
    auto list = form(kList);
    auto horse = form(kHorse);
    REQUIRE(list != VarValue::None());
    REQUIRE(horse != VarValue::None());
    CHECK(vm.DynamicCast(list, "LeveledActor"));
    CHECK(vm.DynamicCast(list, "Form"));
    CHECK(static_cast<int>(call(list, "GetFormID", {})) == kList);
    CHECK(static_cast<int>(call(list, "GetType", {})) == 44);
    call(list, "AddForm", { horse, VarValue(3) });
    auto entries = world.scriptAddedForms.GetLeveledList(kList);
    REQUIRE(entries);
    REQUIRE(entries->size() == 1);
    CHECK(entries->front().formId == kHorse);
    CHECK(entries->front().level == 3);
    CHECK(entries->front().count == 1);
    int count = static_cast<int>(call(list, "GetNumForms", {}));
    REQUIRE(count > 1);
    CHECK(call(list, "GetNthForm", { VarValue(count - 1) }) == horse);
    call(list, "Revert", {});
    CHECK(world.scriptAddedForms.GetLeveledList(kList) == nullptr);
    CHECK(static_cast<int>(call(list, "GetNumForms", {})) == count - 1);
  }

  SECTION("An item list keeps the requested count")
  {
    constexpr int32_t kList = 0x10bf6a;
    auto list = form(kList);
    auto gold = form(0xf);
    REQUIRE(list != VarValue::None());
    REQUIRE(gold != VarValue::None());
    call(list, "AddForm", { gold, VarValue(1), VarValue(3) });
    auto entries = world.scriptAddedForms.GetLeveledList(kList);
    REQUIRE(entries);
    REQUIRE(entries->size() == 1);
    CHECK(entries->front().count == 3);
    CHECK(call(list, "GetNthForm", { VarValue(1) }) == gold);
    call(list, "Revert", {});
    CHECK(static_cast<int>(call(list, "GetNumForms", {})) == 1);
  }

  SECTION("A form list keeps one copy and reverts to its original records")
  {
    auto list = form(0x21e81);
    auto gold = form(0xf);
    REQUIRE(list != VarValue::None());
    REQUIRE(gold != VarValue::None());
    call(list, "AddForm", { gold });
    call(list, "AddForm", { gold });
    REQUIRE(static_cast<int>(call(list, "GetSize", {})) == 3);
    CHECK(call(list, "GetAt", { VarValue(0) }) == gold);
    call(list, "Revert", {});
    CHECK(static_cast<int>(call(list, "GetSize", {})) == 2);
    CHECK(call(list, "GetAt", { VarValue(0) }) == form(0x4e4bb));
  }

  SECTION("A form list gives back the live reference the script added")
  {
    auto list = form(0x21e81);
    REQUIRE(list != VarValue::None());
    const auto id = world.GenerateFormId();
    auto create = [&] {
      world.AddForm(std::make_unique<MpObjectReference>(
                      LocationalData{ {}, {}, FormDesc::Tamriel() },
                      server.CreateFormCallbacks(), 0xe87, "STAT"),
                    id);
      return VarValue(world.GetFormAt<MpObjectReference>(id).ToGameObject());
    };
    const auto ref = create();
    call(list, "AddForm", { ref });
    call(list, "AddForm", { ref });
    CHECK(static_cast<int>(call(list, "GetSize", {})) == 3);
    CHECK(static_cast<int>(call(list, "Find", { ref })) == 0);
    CHECK(static_cast<bool>(call(list, "HasForm", { ref })));
    const auto first = call(list, "GetAt", { VarValue(0) });
    CHECK(GetFormPtr<MpObjectReference>(first) ==
          &world.GetFormAt<MpObjectReference>(id));
    CHECK(call(list, "GetAt", { VarValue(1) }) == form(0x4e4bb));
    call(list, "RemoveAddedForm", { ref });
    CHECK_FALSE(static_cast<bool>(call(list, "HasForm", { ref })));
    call(list, "AddForm", { ref });
    world.DestroyForm(id);
    CHECK(static_cast<int>(call(list, "GetSize", {})) == 2);
    CHECK(call(list, "GetAt", { VarValue(0) }) == form(0x4e4bb));

    // Reusing the ID must not put a different object in the list.
    const auto replacement = create();
    CHECK_FALSE(static_cast<bool>(call(list, "HasForm", { replacement })));
    call(list, "AddForm", { replacement });
    CHECK(call(list, "GetAt", { VarValue(0) }) == replacement);
    call(replacement, "Delete", {});
    REQUIRE(world.GetFormAt<MpObjectReference>(id).IsDeleted());
    call(list, "AddForm", { replacement });
    CHECK(static_cast<int>(call(list, "GetSize", {})) == 2);
    CHECK(call(list, "GetAt", { VarValue(0) }) == form(0x4e4bb));
  }
}

// THORNSWOOD (Thornswood #8190). A script can ask about the forms of
// another plugin before anybody connects, including a light one.
TEST_CASE("Game.GetFormFromFile uses the named plugin's own slot",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  auto& world = server.World();
  auto& vm = world.GetPapyrusVm();
  auto find = [&](int32_t id, const char* file) {
    std::vector<VarValue> arguments{ VarValue(id), VarValue(file) };
    return vm.CallStatic("Game", "GetFormFromFile", arguments);
  };
  std::vector<VarValue> args{ VarValue(0x216a9) };
  auto global = vm.CallStatic("Game", "GetFormEx", args);
  REQUIRE(global != VarValue::None());
  CHECK(find(0x216a9, "SKYRIM.ESM") == global);
  CHECK(find(0x216a9, "absent.esp") == VarValue::None());
  CHECK(find(0x216a9, "Skyrim.esm.bak") == VarValue::None());
  CHECK(find(0x216a9, "") == VarValue::None());
  CHECK(find(0, "Skyrim.esm") == VarValue::None());
  CHECK(find(0xffffff, "Skyrim.esm") == VarValue::None());
  // The local part of this door in Dragonborn.esm is 0x20d66.
  auto& door = world.GetFormAt<MpObjectReference>(0x4020d66);
  CHECK(FormIdOf(find(0x20d66, "Dragonborn.esm")) == door.GetFormId());
  CHECK(FormIdOf(find(0x01020d66, "Dragonborn.esm")) == door.GetFormId());
  std::vector<VarValue> unexpected{ VarValue(0x216a9), VarValue(42) };
  CHECK(vm.CallStatic("Game", "GetFormFromFile", unexpected) ==
        VarValue::None());
  std::vector<VarValue> badId{ VarValue("not a number"), VarValue("Skyrim.esm") };
  CHECK(vm.CallStatic("Game", "GetFormFromFile", badId) == VarValue::None());
  std::vector<VarValue> empty;
  CHECK(vm.CallStatic("Game", "GetFormFromFile", empty) == VarValue::None());
}

// THORNSWOOD (Thornswood #8190). The cell's placed actor carries its
// own base and the same sneak state that movement sends to other people.
TEST_CASE("An actor tells a script its base and whether it is sneaking",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  auto& world = server.World();
  world.npcEnabled = true;
  world.npcAllowEssential = true;
  world.npcAllowCrimeFaction = true;
  world.npcSettings["Skyrim.esm"].spawnInInterior = true;
  auto& enemy = world.GetFormAt<MpActor>(0xb2821);
  auto& vm = world.GetPapyrusVm();
  std::vector<VarValue> args;
  auto actor = enemy.ToGameObject();
  auto base = vm.CallMethod(actor.get(), "GetActorBase", args);
  auto record = GetRecordPtr(base);
  REQUIRE(record.rec);
  CHECK(record.ToGlobalId(record.rec->GetId()) == enemy.GetBaseId());
  auto sneaking = [&]() {
    auto result = vm.CallMethod(actor.get(), "IsSneaking", args);
    REQUIRE(result.GetType() == VarValue::kType_Bool);
    return static_cast<bool>(result);
  };
  CHECK_FALSE(sneaking());
  enemy.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking, true);
  CHECK(sneaking());
  enemy.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking, false);
  CHECK_FALSE(sneaking());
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

TEST_CASE("A static call into a script that is not there gives None, and the "
          "script goes on",
          "[Papyrus]")
{
  // THORNSWOOD (Thornswood #10103). Skyrim Unbound's first script calls
  // PapyrusUtil.GetVersion(), a plugin of the game's, which the server has no
  // script of. The machine threw, inside a function that must not, and the
  // server ended before the gamemode loaded.
  using namespace server_scripts_test;
  auto lazy = [](const std::string& name, std::vector<uint8_t> pex) {
    auto structure = Reader({ std::move(pex) }).GetSourceStructures().at(0);
    return PexScript::Lazy{ name, [structure] { return structure; } };
  };
  std::vector<std::string> asked;
  VirtualMachine vm(std::vector<PexScript::Lazy>{
    lazy("Start",
         PexBuilder("Start", "")
           .Function(
             { "OnInit",
               {},
               { { "version", "Int" } },
               { CallStatic("PapyrusUtil", "GetVersion", "version"),
                 Report("version", Id("version")),
                 CallStatic("PapyrusUtil", "GetVersion", "version"),
                 CallStatic("ChildUtil", "GetVersion", "version"),
                 Report("parent", Id("version")),
                 CallStatic("BrokenUtil", "GetVersion", "version"),
                 Report("broken", Id("version")), Report("end", Int(1)) } })
           .Build()),
    // Here, but the script it extends is not.
    lazy("ChildUtil",
         PexBuilder("ChildUtil", "PapyrusUtil")
           .Function({ "GetVersion", {}, {}, {} })
           .Build()),
    // Listed, but can't be read.
    PexScript::Lazy{ "BrokenUtil", []() -> std::shared_ptr<PexScript> {
                      throw std::runtime_error("failed to load");
                    } } });
  vm.SetMissingScriptHandler(
    [&asked](std::string name) -> std::optional<PexScript::Lazy> {
      asked.push_back(name);
      return std::nullopt;
    });
  std::vector<Hit> hits;
  vm.RegisterFunction(
    "ThornswoodTestProbe", "Hit", FunctionType::GlobalFunction,
    [&hits](VarValue, std::vector<VarValue> args) {
      hits.push_back({ static_cast<const char*>(args.at(0)), args.at(1) });
      return VarValue::None();
    });

  std::vector<VarValue> none;
  vm.CallStatic("Start", "OnInit", none);

  REQUIRE(hits.size() == 4);
  REQUIRE(hits[0].tag == "version");
  REQUIRE(hits[0].value == VarValue::None());
  REQUIRE(hits[1].tag == "parent");
  REQUIRE(hits[1].value == VarValue::None());
  REQUIRE(hits[2].tag == "broken");
  REQUIRE(hits[2].value == VarValue::None());
  REQUIRE(hits[3].tag == "end");
  // Looked for once: a script calls these in loops, and a look lists every
  // script the server has.
  REQUIRE(asked == std::vector<std::string>{ "PapyrusUtil" });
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
    events.emplace_back(event.GetName(), event.GetArgumentsJsonArray());
    if (refuseDeath && std::string(event.GetName()) == "onDying") {
      return false;
    }
    if (std::string(event.GetName()) == "onEffectPlacedActor") {
      heard.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      worldState.GetFormAt<MpActor>(heard.back().at(0).get<uint32_t>())
        .SetServerControlled(true);
    }
    return true;
  }

  // Thornswood #9919. The arguments of every event of this name, in order.
  std::vector<nlohmann::json> Heard(const std::string& name) const
  {
    std::vector<nlohmann::json> res;
    for (const auto& [event, arguments] : events) {
      if (event == name) {
        res.push_back(nlohmann::json::parse(arguments));
      }
    }
    return res;
  }

  std::vector<nlohmann::json> heard;
  std::vector<std::pair<std::string, std::string>> events;
  bool refuseDeath = false;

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
  uint32_t spell;

  explicit SpellFight(const std::shared_ptr<MemoryScriptStorage>& scripts,
                      uint32_t spell_ = kScriptedSpell)
    : Server(scripts)
    , spell(spell_)
  {
    AttachSkyrimFiles(*partOne);
    partOne->SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    partOne->AddListener(listener);
    DoConnect(*partOne, 0);
    partOne->CreateActor(0xff000001, { 0.f, 0.f, 0.f }, 0.f, 0x3c);
    caster = &World().GetFormAt<MpActor>(0xff000001);
    GiveStoredAppearance(*caster, NordAppearance());
    partOne->SetUserActor(0, 0xff000001);
    caster->AddSpell(spell);
    Equipment eq = caster->GetEquipment();
    eq.rightSpell = spell;
    caster->SetEquipment(eq);
    bandit = &AddBandit(0xff000002);
  }

  MpActor& AddBandit(uint32_t formId, uint32_t baseId = kLeveledBandit)
  {
    World().AddForm(std::make_unique<MpActor>(
                      LocationalData{ { 50.f, 0.f, 0.f }, NiPoint3(),
                                      caster->GetCellOrWorld() },
                      FormCallbacks::DoNothing(), baseId),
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
    cast.data.spell = spell;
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
    hit.data.source = spell;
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

  // In the place of the first one, whose copy goes with it (Thornswood
  // #10588).
  REQUIRE(fight.Reported("finish").size() == 1);
  // The target's death ends its effect, which takes its copy away; the other
  // bandit's stays.
  auto& effects = world.GetMagicEffectScripts();
  REQUIRE(effects.EffectsOn(fight.bandit->GetFormId()).size() == 1);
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

TEST_CASE("PlaceActorAtMe at a person makes a copy that looks like them and "
          "fights them",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  auto& world = fight.World();
  fight.partOne->CreateActor(0xff000004, { 50.f, 0.f, 0.f }, 0.f, 0x3c);
  auto& person = world.GetFormAt<MpActor>(0xff000004);
  auto face = NordAppearance();
  face["name"] = "Oberyn";
  face["isFemale"] = true;
  GiveStoredAppearance(person, face);

  // What they wear and hold, a quest's own item among it, and what they only
  // carry.
  constexpr uint32_t kIronHelmet = 0x12e4d, kIronSword = 0x12eb7;
  Inventory::Entry helmet(kIronHelmet, 1), sword(kIronSword, 1);
  helmet.SetWorn(Inventory::Worn::Right);
  helmet.health = 1.1f;
  sword.SetWorn(Inventory::Worn::Right);
  sword.reference = 0xff00abcd;
  Equipment worn;
  worn.inv.entries = { helmet, sword, Inventory::Entry(0xf, 100) };
  person.SetEquipment(worn);
  DoConnect(*fight.partOne, 1);
  fight.partOne->SetUserActor(1, person.GetFormId());

  fight.partOne->knownNames.SetOnlyKnown(true);
  fight.partOne->Messages().clear();
  // A harmful effect puts whoever it lands on in a fight with its caster, a
  // person as well as an NPC (the Banish case holds that part). This one of
  // Skyrim's own harms nobody, so the case says it.
  person.RecordServerCombatTarget(fight.caster->GetFormId());
  fight.Cast();
  fight.HitWithSpell(person.GetFormId());
  REQUIRE(fight.Reported("start").size() == 1);
  REQUIRE(static_cast<bool>(fight.Reported("hostile").at(0)));
  const uint32_t copyId = FormIdOf(fight.Reported("ghost").at(0));
  REQUIRE(fight.listener->heard.size() == 1);
  REQUIRE(fight.listener->heard[0].at(0) == copyId);

  // It is nobody's character, and the server runs it.
  auto& copy = world.GetFormAt<MpActor>(copyId);
  REQUIRE_FALSE(copy.IsCreatedAsPlayer());
  REQUIRE(copy.IsServerControlled());
  REQUIRE(copy.GetCopiedPerson() == person.GetFormId());
  REQUIRE(copy.GetServerCombatTarget() == person.GetFormId());

  // Their face, their race, their values and what they wear.
  REQUIRE(copy.GetAppearanceAsJson() == person.GetAppearanceAsJson());
  REQUIRE(copy.GetRaceId() == person.GetRaceId());
  REQUIRE(copy.GetBaseValues().health == person.GetBaseValues().health);
  REQUIRE(copy.GetBaseValues().stamina == person.GetBaseValues().stamina);
  const auto held = copy.GetEquipment().inv.entries;
  REQUIRE(held.size() == 2);
  REQUIRE(held[0].baseId == kIronHelmet);
  REQUIRE(held[0].health == 1.1f);
  REQUIRE(held[1].baseId == kIronSword);
  REQUIRE(copy.GetEquippedWeapon()[1]->baseId == kIronSword);
  // The copy's own, that nobody takes off it, and never the quest's item.
  REQUIRE(copy.GetInventory().entries.size() == 2);
  for (const auto& entries : { held, copy.GetInventory().entries }) {
    for (const auto& entry : entries) {
      REQUIRE(entry.npcEquipment.value_or(false));
      REQUIRE_FALSE(entry.reference);
    }
  }
  REQUIRE(person.GetEquipment() == worn);

  // The caster's game is told to draw the face and not a base, and a name it
  // does not know is not given away by the copy.
  std::vector<CreateActorMessage> told;
  for (auto& m : fight.partOne->Messages()) {
    auto create = dynamic_cast<CreateActorMessage*>(m.message.get());
    if (create && m.userId == 0 && create->refrId == copyId) {
      told.push_back(*create);
    }
  }
  REQUIRE(told.size() >= 1);
  for (const auto& create : told) {
    REQUIRE(create.baseId.value_or(0) == 0); // What a person is sent with.
    REQUIRE(create.appearance);
    REQUIRE(create.appearance->isFemale);
    REQUIRE(create.appearance->name == KnownNames::kStranger);
    REQUIRE(create.equipment);
    REQUIRE(create.equipment->inv.entries.size() == 2);
  }
  auto& names = fight.partOne->knownNames;
  REQUIRE(names.Knows(copy, person));
  names.SetKnown(world, fight.caster->GetFormId(), { person.GetFormId() });
  REQUIRE(names.Knows(copy, *fight.caster));
  DoDisconnect(*fight.partOne, 1);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("The base everybody shares, placed at no person, copies nobody",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  const auto everybody =
    fight.World().GetEspm().GetBrowser().LookupById(0x7);
  const VarValue base(std::make_shared<EspmGameObject>(everybody));
  PapyrusObjectReference references;
  const VarValue placed = references.PlaceActorAtMe(
    fight.bandit->ToVarValue(), { base, VarValue(4), VarValue::None() });
  REQUIRE(placed == VarValue::None());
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
                   std::vector<uint32_t> keywords = {}) {
    return PerkEntryPoints::LandingConditionsHold(
      *fight.caster, *fight.bandit, lookup, kScriptedEffect, conditions,
      { {}, keywords });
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

// THORNSWOOD (Thornswood #9919). The scripts of Odin's frost spells, Destroy
// Living, Banish, Soul Trap and Accelerated Decay called functions the server
// did not have, so none of them started. Each test's scripts call what the
// game's own do, read from the compiled scripts.
namespace server_scripts_test {

// An effect's script with a start and a finish, both given their target and
// caster as the game gives them.
std::shared_ptr<MemoryScriptStorage> EffectScript(
  const std::string& name, std::vector<PexInstruction> start,
  std::vector<PexInstruction> finish = {},
  std::vector<std::pair<std::string, std::string>> locals = {},
  std::shared_ptr<MemoryScriptStorage> scripts =
    std::make_shared<MemoryScriptStorage>())
{
  const std::vector<std::pair<std::string, std::string>> params = {
    { "akTarget", "Actor" }, { "akCaster", "Actor" }
  };
  scripts->Put(name,
               PexBuilder(name, "ActiveMagicEffect")
                 .Function({ "OnEffectStart", params, locals, start })
                 .Function({ "OnEffectFinish", params, locals, finish })
                 .Build());
  return scripts;
}

// ODN_Slow_Script's: SpeedMult by its SpeedDelta, then CarryWeight a little,
// which has the game look at the speed again.
std::shared_ptr<MemoryScriptStorage> SlowScript(const std::string& name)
{
  auto mod = [](const char* value, float delta) {
    return CallMethod("ModActorValue", "akTarget", "::NoneVar",
                      { Str(value), Float(delta) });
  };
  return EffectScript(name,
                      { mod("SpeedMult", -50.f), mod("CarryWeight", -0.01f),
                        CallMethod("GetActorValue", "akTarget", "speed",
                                   { Str("SpeedMult") }),
                        Report("speed", Id("speed")) },
                      { mod("SpeedMult", 50.f), mod("CarryWeight", 0.01f) },
                      { { "speed", "Float" } });
}

}

TEST_CASE("A frost spell's script slows whoever it lands on, and lets go of "
          "them when it ends",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SlowScript(kScriptedEffectScript));
  auto& effects = fight.World().GetMagicEffectScripts();
  auto& bandit = *fight.bandit;
  const auto usual = bandit.GetServerMovementSpeeds();
  REQUIRE(usual.run > 0.f);

  fight.Cast();
  fight.HitWithSpell(bandit.GetFormId());
  REQUIRE(static_cast<double>(fight.Reported("speed").at(0)) == 50.0);
  REQUIRE(bandit.GetServerMovementSpeeds().run == usual.run / 2);
  REQUIRE(bandit.GetServerMovementSpeeds().walk == usual.walk / 2);

  auto held = effects.EffectsOn(bandit.GetFormId());
  REQUIRE(held.size() == 1);
  effects.Finish(held[0]);
  REQUIRE(bandit.GetServerMovementSpeeds().run == usual.run);
  REQUIRE(bandit.GetValueModsDump() == "[]");
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A person's own game is told what scripts hold on their values",
          "[SpellLanding][espm]")
{
  using namespace server_scripts_test;
  SpellFight fight(SimulacrumScripts());
  auto& person = *fight.caster;
  auto told = [&] {
    std::vector<std::string> res;
    for (const auto& update :
         FindRefrMessage<UpdatePropertyMessage>(*fight.partOne,
                                                person.GetFormId())
           .filteredMessages) {
      if (update.propName == "valueMods") {
        res.push_back(update.dataDump);
      }
    }
    fight.partOne->Messages().clear();
    return res;
  };
  told();
  person.ModActorValue(espm::ActorValue::CarryWeight, -0.5f);
  person.ModActorValue(espm::ActorValue::SpeedMult, -50.f);
  // SpeedMult first, however they came: the game looks at it again when
  // CarryWeight changes.
  REQUIRE(told() ==
          std::vector<std::string>{
            R"([["CarryWeight",-0.5]])",
            R"([["SpeedMult",-50.0],["CarryWeight",-0.5]])" });
  person.ModActorValue(espm::ActorValue::SpeedMult, 50.f);
  person.ModActorValue(espm::ActorValue::CarryWeight, 0.5f);
  REQUIRE(told().back() == "[]");

  // A value with a bar moves with its maximum.
  const float most = person.GetMaximumValues().health;
  person.ModActorValue(espm::ActorValue::Health, 50.f);
  REQUIRE(person.GetMaximumValues().health == most + 50.f);
  REQUIRE(person.GetActorValues().healthPercentage == 1.f);
  person.ModActorValue(espm::ActorValue::Health, -50.f);
  REQUIRE(person.GetMaximumValues().health == most);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("An effect that dispels by its keywords ends the one before it, and "
          "a stream keeps one effect going",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  // Skyrim.esm's InfluenceAggDownFFAimed: a script, keywords, and the flag
  // to dispel effects with them, as Odin's slows have.
  constexpr uint32_t kDispels = 0x4dee7;
  SpellFight fight(SlowScript("SayOnHitByMagicEffectScript"));
  auto& effects = fight.World().GetMagicEffectScripts();
  auto& bandit = *fight.bandit;
  const float usual = bandit.GetServerMovementSpeeds().run;
  auto time = std::chrono::system_clock::now();
  fight.World().SetTimerClock([&] { return time; });
  auto wait = [&](int seconds) {
    time += std::chrono::seconds(seconds);
    fight.World().Tick();
  };
  const espm::Effects::Effect slow{ kDispels, 0.f, 0, 5 };

  effects.OnEffectApplied(bandit, fight.caster, slow);
  effects.OnEffectApplied(bandit, fight.caster, slow);
  REQUIRE(fight.Reported("speed").size() == 2);
  REQUIRE(effects.EffectsOn(bandit.GetFormId()).size() == 1);
  REQUIRE(bandit.GetServerMovementSpeeds().run == usual / 2);

  // Held on them by a stream, it starts no more, and lasts its five seconds
  // from the last of it.
  wait(4);
  effects.OnEffectApplied(bandit, fight.caster, slow, true);
  REQUIRE(fight.Reported("speed").size() == 2);
  wait(4);
  REQUIRE(bandit.GetServerMovementSpeeds().run == usual / 2);
  wait(2);
  REQUIRE(bandit.GetServerMovementSpeeds().run == usual);
  REQUIRE(effects.EffectsOn(bandit.GetFormId()).empty());
  DoDisconnect(*fight.partOne, 0);
  fight.World().SetTimerClock({});
}

TEST_CASE("A stream lands for as long as its hand holds it, and while its "
          "projectile flies",
          "[SpellLanding]")
{
  using namespace std::chrono_literals;
  MpActor actor(LocationalData(), FormCallbacks::DoNothing());
  const auto start = std::chrono::system_clock::time_point{ 1000s };
  constexpr uint32_t kSpell = 0x100, kOther = 0x101, kA = 1, kB = 2;

  actor.BeginSpellStream(1, kSpell, 1.5f, 2000ms);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start) == 1.5f);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start + 60s) == 1.5f);
  REQUIRE(actor.TakeSpellLanding(kSpell, kB, start + 60s) == 1.5f);
  REQUIRE_FALSE(actor.TakeSpellLanding(kOther, kA, start));

  // The other hand's end is not this one's.
  actor.EndSpellStream(0, start + 60s);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start + 63s));
  actor.EndSpellStream(1, start + 70s);
  REQUIRE(actor.TakeSpellLanding(kSpell, kA, start + 71s));
  REQUIRE_FALSE(actor.TakeSpellLanding(kSpell, kA, start + 72s));
}

TEST_CASE("Destroy Living is one blow of its caster's, which the gamemode is "
          "asked about once",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  // ODN_SlayLiving_Script's: damage past all health, then Kill.
  auto scripts = EffectScript(
    kScriptedEffectScript,
    { CallMethod("GetActorValue", "akTarget", "health", { Str("Health") }),
      Report("health", Id("health")),
      CallMethod("DamageActorValue", "akTarget", "::NoneVar",
                 { Str("Health"), Float(99999.f) }),
      CallMethod("Kill", "akTarget", "::NoneVar", { Id("akCaster") }),
      CallStatic("Game", "TriggerScreenBlood", "::NoneVar", { Int(10) }) },
    {}, { { "health", "Float" } });
  SpellFight fight(scripts);
  auto& world = fight.World();
  REQUIRE(world.GetMagicEffectScripts().CanRunWhole(kScriptedEffect));
  const uint32_t casterId = fight.caster->GetFormId();
  const uint32_t banditId = fight.bandit->GetFormId();

  // Somebody the gamemode keeps alive (they go down instead) is asked for
  // once, and lives.
  auto& person = fight.AddPerson(*fight.caster, 0xff000004);
  fight.listener->refuseDeath = true;
  fight.Cast();
  fight.HitWithSpell(person.GetFormId());
  REQUIRE_FALSE(person.IsDead());
  REQUIRE(fight.listener->Heard("onDying").size() == 1);
  REQUIRE(fight.listener->Heard("onDying")[0].at(0) == person.GetFormId());
  REQUIRE(fight.listener->Heard("onDying")[0].at(1) == casterId);

  fight.listener->refuseDeath = false;
  fight.HitWithSpell(banditId);
  REQUIRE(std::abs(static_cast<double>(fight.Reported("health").at(1)) -
                   fight.bandit->GetMaximumValues().health) < 0.01);
  REQUIRE(fight.bandit->IsDead());
  REQUIRE(fight.listener->Heard("onDeath") ==
          std::vector<nlohmann::json>{ { banditId, casterId } });
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A spell that brings whoever dies under it to ash hears the death",
          "[Papyrus][SpellLanding][Death][espm]")
{
  using namespace server_scripts_test;
  // Destroy Living's magicAttachAshPileOnDeath: it waits for its target's
  // death.
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    kScriptedEffectScript,
    PexBuilder(kScriptedEffectScript, "ActiveMagicEffect")
      .Function({ "OnDying",
                  { { "akKiller", "Actor" } },
                  { { "victim", "Actor" }, { "stage", "Int" } },
                  { CallMethod("GetTargetActor", "self", "victim"),
                    PropGet("CritStage_DisintegrateEnd", "victim", "stage"),
                    CallMethod("SetCriticalStage", "victim", "::NoneVar",
                               { Id("stage") }),
                    CallMethod("AttachAshPile", "victim", "::NoneVar",
                               { PexValue{} }),
                    Report("dying", Id("akKiller")) } })
      .Build());
  SpellFight fight(scripts);
  auto& bandit = *fight.bandit;
  auto pile = [&] {
    return bandit.GetDynamicFields().GetValueDump(
      MpObjectReference::kAshPileProperty);
  };

  fight.Cast();
  fight.HitWithSpell(bandit.GetFormId());
  REQUIRE(fight.Reported("dying").empty());
  REQUIRE(pile() == "null");

  bandit.Kill(fight.caster);
  REQUIRE(fight.Reported("dying").size() == 1);
  REQUIRE(bandit.GetDynamicFields().GetValueDump("criticalStage") == "4");
  REQUIRE(pile() != "null");
  REQUIRE(fight.World()
            .GetMagicEffectScripts()
            .EffectsOn(bandit.GetFormId())
            .empty());
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A body that turned to ash leaves a pile that opens it, until it "
          "stands up again",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  // magicAttachAshPileOnDeath's, on the dead.
  auto scripts = EffectScript(
    kScriptedEffectScript,
    { PropGet("CritStage_DisintegrateStart", "akTarget", "stage"),
      Report("begins", Id("stage")),
      PropGet("CritStage_DisintegrateEnd", "akTarget", "stage"),
      CallMethod("SetCriticalStage", "akTarget", "::NoneVar",
                 { Id("stage") }),
      CallMethod("AttachAshPile", "akTarget", "::NoneVar", { PexValue{} }) },
    {}, { { "stage", "Int" } });
  SpellFight fight(scripts);
  auto& world = fight.World();
  auto& bandit = *fight.bandit;

  // The living leave none.
  bandit.AttachAshPile(0x1b);
  REQUIRE(bandit.GetDynamicFields().GetValueDump(
            MpObjectReference::kAshPileProperty) == "null");

  bandit.Kill(fight.caster);
  fight.Cast();
  fight.HitWithSpell(bandit.GetFormId()); // Its conditions allow the dead.
  REQUIRE(static_cast<int32_t>(fight.Reported("begins").at(0)) == 3);
  REQUIRE(bandit.GetDynamicFields().GetValueDump("criticalStage") == "4");
  const auto pileId = static_cast<uint32_t>(std::stoul(
    bandit.GetDynamicFields().GetValueDump(
      MpObjectReference::kAshPileProperty)));
  auto& pile = world.GetFormAt<MpObjectReference>(pileId);
  REQUIRE(pile.GetBaseId() == 0x1b);
  REQUIRE(pile.GetPos() == bandit.GetPos());

  // A press on the pile is one on the body.
  pile.Activate(*fight.caster);
  REQUIRE(fight.listener->Heard("onActivate").size() == 1);
  REQUIRE(fight.listener->Heard("onActivate")[0].at(0) ==
          bandit.GetFormId());

  bandit.Respawn(false);
  REQUIRE_FALSE(bandit.IsDead());
  REQUIRE(bandit.GetDynamicFields().GetValueDump("criticalStage") == "null");
  const auto gone = world.LookupFormById(pileId);
  REQUIRE((!gone || gone->AsObjectReference()->IsDeleted()));
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("Banish sends back what somebody summoned, by its level, and "
          "nothing else",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  // Skyrim.esm's Banish Daedra, to level 15, and its Flame Atronach, level 5,
  // and Storm Atronach, level 30.
  constexpr uint32_t kBanishDaedra = 0x6d22c, kBanishEffect = 0x6d22b;
  constexpr uint32_t kFlameAtronach = 0x23aa6, kStormAtronach = 0x23aa8;
  auto scripts = EffectScript(
    "magicBanishScript",
    { Report("banished", Id("akTarget")) });
  EffectScript(
    "SayOnHitByMagicEffectScript",
    { CallMethod("GetCurrentScene", "akTarget", "scene"),
      CallMethod("IsCommandedActor", "akTarget", "answer"),
      Report("commanded", Id("answer")),
      CallMethod("IsPlayerTeammate", "akTarget", "answer"),
      CallMethod("IsInCombat", "akTarget", "answer"),
      Report("fighting", Id("answer")),
      PropGet("Value", "::ItWasNonHostileTimer_var", "value"),
      Report("global", Id("value")),
      CallMethod("Say", "akTarget", "::NoneVar",
                 { PexValue{}, PexValue{}, Int(0) }) },
    {},
    { { "scene", "Scene" }, { "answer", "Bool" }, { "value", "Float" } },
    scripts);
  SpellFight fight(scripts, kBanishDaedra);
  auto& world = fight.World();
  auto& weak = fight.AddBandit(0xff000010, kFlameAtronach);
  auto& strong = fight.AddBandit(0xff000011, kStormAtronach);
  auto& wild = fight.AddBandit(0xff000012, kFlameAtronach);
  for (auto summon : { &weak, &strong }) {
    summon->SetPropertyValueDump("thornswoodNpcSummon",
                                 R"({"caster":4278190082})", false, false);
  }
  REQUIRE(world.GetMagicEffectScripts().CanRunWhole(kBanishEffect));

  fight.Cast();
  for (const auto id : { strong.GetFormId(), wild.GetFormId(),
                         fight.bandit->GetFormId(), weak.GetFormId() }) {
    fight.HitWithSpell(id);
  }
  REQUIRE(fight.listener->Heard("onEffectBanish") ==
          std::vector<nlohmann::json>{
            { weak.GetFormId(), fight.caster->GetFormId(), kBanishEffect } });
  REQUIRE(fight.Reported("banished").size() == 1);
  REQUIRE(FormIdOf(fight.Reported("banished")[0]) == weak.GetFormId());
  REQUIRE(static_cast<bool>(fight.Reported("commanded").at(0)));
  REQUIRE(static_cast<bool>(fight.Reported("fighting").at(0)));

  // The staff of the same spell does as the spell does.
  constexpr uint32_t kStaff = 0x29b79, kStaffEnchantment = 0x29b4f;
  Equipment held;
  held.inv.AddItem(kStaff, 1);
  held.inv.entries[0].SetWorn(Inventory::Worn::Right);
  fight.caster->AddItem(kStaff, 1);
  fight.caster->SetEquipment(held);
  fight.spell = kStaffEnchantment;
  fight.HitWithSpell(weak.GetFormId());
  REQUIRE(fight.listener->Heard("onEffectBanish").size() == 1); // No cast yet.
  fight.Cast();
  fight.HitWithSpell(weak.GetFormId());
  REQUIRE(fight.listener->Heard("onEffectBanish").size() == 2);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("Soul Trap fills the smallest empty gem the soul fits when its "
          "target dies",
          "[Papyrus][SpellLanding][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kSoulTrap = 0x4dba4;
  constexpr uint32_t kPetty = 0x2e4e2;
  constexpr uint32_t kGrand = 0x2e4fc, kBlack = 0x2e500, kBlackFull = 0x2e504;
  constexpr uint32_t kWolf = 0x23abe; // EncWolf, level 2
  // magicSoulTrapFXScript's finish, without its wait.
  auto scripts =
    EffectScript("magicSoulTrapFXScript", {},
                 { CallMethod("TrapSoul", "akCaster", "trapped",
                              { Id("akTarget") }),
                   Report("trapped", Id("trapped")) },
                 { { "trapped", "Bool" } });
  EffectScript("SayOnHitByMagicEffectScript", {}, {}, {}, scripts);
  SpellFight fight(scripts, kSoulTrap);
  auto& person = *fight.caster;
  auto& wolf = fight.AddBandit(0xff000010, kWolf);
  person.AddItem(kGrand, 1);
  person.AddItem(kPetty, 1);
  person.AddItem(kBlack, 1);
  auto count = [&](uint32_t base) {
    return person.GetInventory().GetItemCount(base);
  };

  fight.Cast();
  fight.HitWithSpell(wolf.GetFormId());
  REQUIRE(fight.Reported("trapped").empty());
  wolf.Kill(&person);
  REQUIRE(fight.Reported("trapped").size() == 1);
  REQUIRE(static_cast<bool>(fight.Reported("trapped")[0]));
  // The petty gem's record names no filled gem (only the grand and the black
  // one's do), so it stays itself with the soul in it.
  auto gemOf = [&](uint32_t base) {
    const auto& entries = person.GetInventory().entries;
    const auto it =
      std::find_if(entries.begin(), entries.end(),
                   [&](const auto& entry) { return entry.baseId == base; });
    REQUIRE(it != entries.end());
    return *it;
  };
  REQUIRE(count(kPetty) == 1);
  REQUIRE(gemOf(kPetty).soul == 1);
  REQUIRE(count(kGrand) == 1);
  REQUIRE_FALSE(gemOf(kGrand).soul);

  // A soul is taken once a death.
  REQUIRE_FALSE(SoulTrap::Trap(person, wolf));

  // A bandit is one of the peoples: only a black gem holds such a soul.
  fight.Cast();
  fight.HitWithSpell(fight.bandit->GetFormId());
  fight.bandit->Kill(&person);
  REQUIRE(count(kBlack) == 0);
  REQUIRE(count(kBlackFull) == 1);
  REQUIRE(count(kGrand) == 1);

  // A person's soul is their own.
  auto& other = fight.AddPerson(person, 0xff000004);
  person.AddItem(kBlack, 1);
  other.Kill(&person);
  REQUIRE_FALSE(SoulTrap::Trap(person, other));
  REQUIRE(count(kBlack) == 1);

  // Nothing empty that fits: the soul is not lost with it.
  auto& second = fight.AddBandit(0xff000011, kWolf);
  person.RemoveItems({ { kGrand, 1 } });
  person.RemoveItems({ { kBlack, 1 } });
  second.Kill(&person);
  REQUIRE_FALSE(SoulTrap::Trap(person, second));
  person.AddItem(kGrand, 1);
  REQUIRE(SoulTrap::Trap(person, second));
  // Not full: the same gem, with a petty soul in it.
  REQUIRE(gemOf(kGrand).soul == 1);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A spell a script casts from a body hurts those around it and not "
          "its caster",
          "[SpellLanding][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kFireball = 0x1c789; // Skyrim.esm, 40 fire, 15 feet
  SpellFight fight(SimulacrumScripts());
  auto& body = *fight.bandit;
  auto& beside = fight.AddBandit(0xff000010);
  // The bandit is drawn from a leveled list, and one of its draws has 35
  // health, which this spell kills outright: a dead body fights nobody.
  beside.SetNpcCombatStats(nlohmann::json{ { "health", 100 } });
  auto& away = fight.AddBandit(0xff000011);
  away.SetPos({ 1000.f, 0.f, 0.f });
  body.Kill(fight.caster);

  ScriptedCast::Cast(*fight.caster, body, kFireball);
  REQUIRE(beside.GetActorValues().healthPercentage < 1.f);
  REQUIRE_FALSE(beside.IsDead());
  REQUIRE(beside.GetServerCombatTarget() == fight.caster->GetFormId());
  REQUIRE(away.GetActorValues().healthPercentage == 1.f);
  REQUIRE(fight.caster->GetActorValues().healthPercentage == 1.f);
  REQUIRE(body.IsDead());
  DoDisconnect(*fight.partOne, 0);
}

// THORNSWOOD (Thornswood #10588). Every effect of a spell runs its own scripts
// where it lands, whatever kind of effect it is, and the server knows whose
// spell is on whom. Each test's scripts call what the game's own do, read from
// the compiled scripts.
TEST_CASE("A damage spell and an armour spell run their scripts too, and "
          "Dispel Spell ends all of one",
          "[Papyrus][SpellLanding][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kFirebolt = 0x12fd0, kOakflesh = 0x5ad5c;
  constexpr uint32_t kArmorSpellKeyword = 0x1ea72;
  auto scripts =
    EffectScript("MG01FireEffectScript", { Report("burnt", Id("akTarget")) });
  EffectScript(
    "MagicPlayEffectShaderOnHitScript",
    { CallStatic("Game", "GetFormEx", "keyword", { Int(kArmorSpellKeyword) }),
      CallMethod("HasEffectKeyword", "akTarget", "has", { Id("keyword") }),
      Report("armoured", Id("has")) },
    { Report("bare", Id("akTarget")) },
    { { "keyword", "Form" }, { "has", "Bool" } }, scripts);
  SpellFight fight(scripts, kFirebolt);
  auto& effects = fight.World().GetMagicEffectScripts();
  auto& bandit = *fight.bandit;
  auto& person = *fight.caster;

  fight.Cast();
  fight.HitWithSpell(bandit.GetFormId());
  REQUIRE(fight.Reported("burnt").size() == 1);
  REQUIRE(FormIdOf(fight.Reported("burnt")[0]) == bandit.GetFormId());
  REQUIRE(bandit.GetActorValues().healthPercentage < 1.f);

  // Cast on oneself, and over itself: one armour and one script.
  fight.spell = kOakflesh;
  person.AddSpell(kOakflesh);
  Equipment eq = person.GetEquipment();
  eq.rightSpell = kOakflesh;
  person.SetEquipment(eq);
  auto armour = [&](const MpActor& actor) {
    return actor.GetHeldValueDelta(espm::ActorValue::DamageResist);
  };
  fight.Cast();
  REQUIRE(fight.Reported("armoured").size() == 1);
  REQUIRE(static_cast<bool>(fight.Reported("armoured")[0]));
  const float once = armour(person);
  REQUIRE(once > 0.f);
  fight.Cast();
  REQUIRE(fight.Reported("armoured").size() == 2);
  REQUIRE(fight.Reported("bare").size() == 1);
  REQUIRE(effects.EffectsOn(person.GetFormId()).size() == 1);
  REQUIRE(armour(person) == once);

  // A script casts it on a bandit, and takes one spell off again.
  ScriptedCast::Cast(bandit, bandit, kOakflesh);
  REQUIRE(armour(bandit) > 0.f);
  REQUIRE(ActiveEffects::HasKeyword(bandit, kArmorSpellKeyword));
  REQUIRE_FALSE(ActiveEffects::EndSpell(bandit, kFirebolt));
  REQUIRE(ActiveEffects::EndSpell(bandit, kOakflesh));
  REQUIRE(armour(bandit) == 0.f);
  REQUIRE_FALSE(ActiveEffects::HasKeyword(bandit, kArmorSpellKeyword));
  REQUIRE(fight.Reported("bare").size() == 2);
  REQUIRE_FALSE(ActiveEffects::EndSpell(bandit, kOakflesh));
  REQUIRE(armour(person) == once);

  ActiveEffects::EndEverySpell(person);
  REQUIRE(armour(person) == 0.f);
  REQUIRE(effects.EffectsOn(person.GetFormId()).empty());
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("A spell a script casts on a friend heals them",
          "[SpellLanding][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kHealOther = 0x12fd2;
  SpellFight fight(std::make_shared<MemoryScriptStorage>());
  auto& person = fight.AddPerson(*fight.caster, 0xff000004);
  ActorValues hurt = person.GetActorValues();
  hurt.healthPercentage = 0.1f;
  person.SetPercentages(hurt);
  ScriptedCast::Cast(*fight.caster, person, kHealOther);
  REQUIRE(person.GetActorValues().healthPercentage > 0.1f);
  REQUIRE(person.GetServerCombatTarget() == 0);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("An effect's script holds whoever it is on where they stand, blinds "
          "them, or has them stand by its caster",
          "[Papyrus][SpellHolds][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  // ODN_Immobilize_Script's, ODN_Flash_Script's and VoiceCharmFactionScript's.
  auto offset = [](float y) {
    return CallMethod("KeepOffsetFromActor", "akTarget", "::NoneVar",
                      { Id("akTarget"), Float(0.f), Float(y), Float(0.f),
                        Float(0.f), Float(0.f), Float(0.f), Float(50.f),
                        Float(100.f) });
  };
  auto dontMove = [](int32_t on) {
    return CallMethod("SetDontMove", "akTarget", "::NoneVar", { Int(on) });
  };
  auto teammate = [](int32_t on) {
    return CallMethod("SetPlayerTeammate", "akTarget", "::NoneVar",
                      { Int(on), Int(0) });
  };
  const auto clear =
    CallMethod("ClearKeepOffsetFromActor", "akTarget", "::NoneVar");
  struct Case
  {
    const char* kind;
    SpellHolds::Kind hold;
    std::vector<PexInstruction> start, finish;
  };
  const Case cases[] = {
    { "rooted",
      SpellHolds::Kind::Rooted,
      { offset(0.f), dontMove(1) },
      { clear, dontMove(0) } },
    { "blind",
      SpellHolds::Kind::Blind,
      { CallMethod("SetHeadTracking", "akTarget", "::NoneVar", { Int(0) }),
        offset(250.f), offset(250.f) },
      { clear } },
    { "command", SpellHolds::Kind::Command, { teammate(1) }, { teammate(0) } },
  };
  for (const auto& one : cases) {
    INFO(one.kind);
    SpellFight fight(
      EffectScript(kScriptedEffectScript, one.start, one.finish));
    auto& bandit = *fight.bandit;
    REQUIRE(
      fight.World().GetMagicEffectScripts().CanRunWhole(kScriptedEffect));
    fight.Cast();
    fight.HitWithSpell(bandit.GetFormId());
    // Asked for once, for as long as the effect lasts, by its caster.
    REQUIRE(fight.listener->Heard("onSpellHold") ==
            std::vector<nlohmann::json>{ { bandit.GetFormId(),
                                           fight.caster->GetFormId(), one.kind,
                                           3600.0, kScriptedSpell } });
    REQUIRE(bandit.GetSpellHold(one.hold));
    REQUIRE(bandit.IsRooted() == (one.hold == SpellHolds::Kind::Rooted));
    REQUIRE(ActiveEffects::EndSpell(bandit, kScriptedSpell));
    REQUIRE_FALSE(bandit.GetSpellHold(one.hold));
    REQUIRE_FALSE(bandit.IsRooted());
    DoDisconnect(*fight.partOne, 0);
  }
}

TEST_CASE("A script asks an actor's level, values, hands and spells",
          "[Papyrus][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kIronSword = 0x12eb7, kIronShield = 0x12eb6;
  constexpr uint32_t kFirebolt = 0x12fd0, kOakflesh = 0x5ad5c;
  constexpr uint32_t kBanditFaction = 0x1bcc0;
  SpellFight fight(std::make_shared<MemoryScriptStorage>());
  auto& bandit = *fight.bandit;
  auto& vm = fight.World().GetPapyrusVm();
  auto object = bandit.ToGameObject();
  auto ask = [&](const char* function, std::vector<VarValue> args = {}) {
    return vm.CallMethod(object.get(), function, args);
  };
  auto form = [&](uint32_t id) {
    return VarValue(std::make_shared<EspmGameObject>(
      fight.World().GetEspm().GetBrowser().LookupById(id)));
  };
  auto idOf = [](const VarValue& value) {
    const auto& record = GetRecordPtr(value);
    return record.rec ? record.ToGlobalId(record.rec->GetId()) : 0;
  };

  REQUIRE(static_cast<int32_t>(ask("GetLevel")) ==
          static_cast<int32_t>(*PerkEntryPoints::LevelOf(bandit)));
  const double base = bandit.GetBaseValues().magicka;
  bandit.ModActorValue(espm::ActorValue::Magicka, 25.f);
  REQUIRE(static_cast<double>(
            ask("GetBaseActorValue", { VarValue("Magicka") })) == base);

  // Crying Eye and Elevram's Sty, which the gamemode reads as an NPC looks
  // around.
  REQUIRE(static_cast<double>(
            ask("GetActorValue", { VarValue("Blindness") })) == 0.0);
  bandit.ModActorValue(static_cast<espm::ActorValue>(84), 100.f);
  REQUIRE(static_cast<double>(
            ask("GetActorValue", { VarValue("Blindness") })) == 100.0);

  Equipment held;
  held.inv.entries.emplace_back(kIronSword, 1);
  held.inv.entries.back().SetWorn(Inventory::Worn::Right);
  held.inv.entries.emplace_back(kIronShield, 1);
  held.inv.entries.back().SetWorn(Inventory::Worn::Right);
  held.leftSpell = kFirebolt;
  bandit.SetEquipment(held);
  REQUIRE(idOf(ask("GetEquippedWeapon", { VarValue(false) })) == kIronSword);
  REQUIRE(ask("GetEquippedWeapon", { VarValue(true) }) == VarValue::None());
  REQUIRE(idOf(ask("GetEquippedShield")) == kIronShield);
  REQUIRE(idOf(ask("GetEquippedSpell", { VarValue(0) })) == kFirebolt);
  REQUIRE(ask("GetEquippedSpell", { VarValue(1) }) == VarValue::None());

  // What a spell knocks out of the hands of an NPC the server runs is still
  // the NPC's, and nobody else's.
  bandit.AddItem(kIronSword, 1);
  ask("UnequipItem", { form(kIronSword), VarValue(false), VarValue(false) });
  ask("DropObject", { form(kIronSword), VarValue(1) });
  REQUIRE(ask("GetEquippedWeapon", { VarValue(false) }) == VarValue::None());
  REQUIRE(idOf(ask("GetEquippedShield")) == kIronShield);
  REQUIRE(bandit.GetInventory().GetItemCount(kIronSword) >= 1);

  std::vector<VarValue> none;
  REQUIRE(static_cast<bool>(vm.CallMethod(
    static_cast<IGameObject*>(form(kFirebolt)), "IsHostile", none)));
  REQUIRE_FALSE(static_cast<bool>(vm.CallMethod(
    static_cast<IGameObject*>(form(kOakflesh)), "IsHostile", none)));

  ask("SetFactionRank", { form(kBanditFaction), VarValue(2) });
  ask("SetFactionRank", { form(kBanditFaction), VarValue(1) });
  int found = 0;
  for (const auto& faction : bandit.GetFactions(-128, 127)) {
    if (faction.formDesc.ToFormId(fight.World().espmFiles) == kBanditFaction) {
      ++found;
      REQUIRE(faction.rank == 1);
    }
  }
  REQUIRE(found == 1);

  bandit.RecordServerCombatTarget(fight.caster->GetFormId());
  REQUIRE(bandit.GetServerCombatTarget() == fight.caster->GetFormId());
  ask("StopCombat");
  REQUIRE(bandit.GetServerCombatTarget() == 0);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("An effect hears the blows and the swings of whoever it is on",
          "[Papyrus][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  // ODN_ClumsyWeapon_Script's, with what it does left out.
  auto scripts = std::make_shared<MemoryScriptStorage>();
  scripts->Put(
    kScriptedEffectScript,
    PexBuilder(kScriptedEffectScript, "ActiveMagicEffect")
      .Function({ "OnEffectStart",
                  { { "akTarget", "Actor" }, { "akCaster", "Actor" } },
                  { { "heard", "Bool" } },
                  { CallMethod("RegisterForAnimationEvent", "self", "heard",
                               { Id("akTarget"), Str("HitFrame") }),
                    Report("registered", Id("heard")),
                    CallMethod("RegisterForAnimationEvent", "self", "heard",
                               { Id("akCaster"), Str("HitFrame") }),
                    Report("registered", Id("heard")) } })
      .Function(
        { "OnAnimationEvent",
          { { "akSource", "ObjectReference" }, { "asEventName", "String" } },
          {},
          { Report("source", Id("akSource")),
            Report("event", Id("asEventName")) } })
      .Function({ "OnHit",
                  { { "akAggressor", "ObjectReference" },
                    { "akSource", "Form" },
                    { "akProjectile", "Projectile" },
                    { "abPowerAttack", "Bool" },
                    { "abSneakAttack", "Bool" },
                    { "abBashAttack", "Bool" },
                    { "abHitBlocked", "Bool" } },
                  {},
                  { Report("struck by", Id("akAggressor")) } })
      .Build());
  SpellFight fight(scripts);
  auto& effects = fight.World().GetMagicEffectScripts();
  auto& bandit = *fight.bandit;
  const espm::Effects::Effect clumsy{ kScriptedEffect, 1.f, 0, 60 };

  effects.OnEffectApplied(bandit, fight.caster, clumsy, false, kScriptedSpell);
  REQUIRE(static_cast<bool>(fight.Reported("registered").at(0)));
  REQUIRE_FALSE(static_cast<bool>(fight.Reported("registered").at(1)));
  effects.OnAnimationEvent(bandit.GetFormId(), "WeaponSwing");
  REQUIRE(fight.Reported("event").empty());
  effects.OnAnimationEvent(bandit.GetFormId(), "HitFrame");
  REQUIRE(fight.Reported("event").size() == 1);
  REQUIRE(std::string(static_cast<const char*>(fight.Reported("event")[0])) ==
          "HitFrame");
  REQUIRE(FormIdOf(fight.Reported("source")[0]) == bandit.GetFormId());

  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = bandit.GetFormId();
  hit.data.source = 0x1f4;
  RawMessageData raw;
  raw.userId = 0;
  fight.partOne->GetActionListener().OnHit(raw, hit);
  REQUIRE(fight.Reported("struck by").size() == 1);
  REQUIRE(FormIdOf(fight.Reported("struck by")[0]) ==
          fight.caster->GetFormId());

  // A person's own swing.
  effects.OnEffectApplied(*fight.caster, fight.caster, clumsy, false,
                          kScriptedSpell);
  static uint8_t relayed[] = { Networking::MinPacketId, '{', '}' };
  raw.unparsed = relayed;
  raw.unparsedLength = std::size(relayed);
  UpdateAnimationMessage swing;
  swing.idx = fight.caster->GetIdx();
  swing.data.animEventName = "attackStart";
  swing.data.numChanges = 1;
  fight.partOne->GetActionListener().OnUpdateAnimation(raw, swing);
  REQUIRE(fight.Reported("event").size() == 2);
  REQUIRE(FormIdOf(fight.Reported("source")[1]) == fight.caster->GetFormId());

  ActiveEffects::EndSpell(bandit, kScriptedSpell);
  effects.OnAnimationEvent(bandit.GetFormId(), "HitFrame");
  REQUIRE(fight.Reported("event").size() == 2);
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("What a spell keeps for a fight happens when each fight begins, for "
          "as long as the spell lasts",
          "[Papyrus][SpellLanding][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kList = 0x82e17; // TrapGasOnHit, any list will do
  constexpr uint32_t kFirebolt = 0x12fd0, kOakflesh = 0x5ad5c;
  // Ocato's Spell Trigger: one effect keeps a spell in a list, another takes
  // it out when a fight begins.
  auto list = CallStatic("Game", "GetFormEx", "list", { Int(kList) });
  auto scripts = EffectScript(
    kScriptedEffectScript,
    { list, CallMethod("GetEquippedSpell", "akTarget", "spell", { Int(1) }),
      CallMethod("Revert", "list", "::NoneVar"),
      CallMethod("AddForm", "list", "::NoneVar", { Id("spell") }) },
    {}, { { "list", "FormList" }, { "spell", "Form" } });
  EffectScript("SayOnHitByMagicEffectScript",
               { list, CallMethod("GetAt", "list", "spell", { Int(0) }),
                 Report("cast", Id("spell")) },
               {}, { { "list", "FormList" }, { "spell", "Form" } }, scripts);
  SpellFight fight(scripts);
  auto& world = fight.World();
  auto time = std::chrono::system_clock::now();
  world.SetTimerClock([&] { return time; });
  auto wait = [&](int seconds) {
    time += std::chrono::seconds(seconds);
    world.Tick();
  };
  auto& effects = world.GetMagicEffectScripts();
  auto& one = *fight.bandit;
  auto& other = fight.AddBandit(0xff000010);
  const uint32_t foe = fight.caster->GetFormId();
  const espm::Effects::Effect keeps{ kScriptedEffect, 0.f, 0, 1800 };
  const espm::Effects::Effect inFight{ 0x4dee7, 0.f, 0, 1800 };

  // Each one's own spell, in a list there is one of.
  for (auto [actor, spell] :
       { std::pair(&one, kFirebolt), std::pair(&other, kOakflesh) }) {
    Equipment eq = actor->GetEquipment();
    eq.rightSpell = spell;
    actor->SetEquipment(eq);
    effects.OnEffectApplied(*actor, actor, keeps, false, kScriptedSpell);
    effects.KeepForFights(actor->GetFormId(), kScriptedSpell, inFight);
  }
  auto cast = [&] {
    std::vector<uint32_t> res;
    for (const auto& value : fight.Reported("cast")) {
      const auto& record = GetRecordPtr(value);
      res.push_back(record.rec ? record.ToGlobalId(record.rec->GetId()) : 0);
    }
    return res;
  };
  wait(1);
  REQUIRE(cast().empty());

  one.RecordServerCombatTarget(foe);
  REQUIRE(cast().empty()); // Not in the middle of the blow.
  wait(1);
  REQUIRE(cast() == std::vector<uint32_t>{ kFirebolt });
  one.RecordServerCombatTarget(foe); // The same fight.
  wait(1);
  REQUIRE(cast().size() == 1);
  other.RecordServerCombatTarget(foe);
  wait(1);
  REQUIRE(cast() == std::vector<uint32_t>{ kFirebolt, kOakflesh });

  one.ForgetServerCombatTarget();
  one.RecordServerCombatTarget(foe);
  wait(1);
  REQUIRE(cast().size() == 3);

  // Dispelled, or its half hour over: nothing more.
  REQUIRE(ActiveEffects::EndSpell(other, kScriptedSpell));
  other.ForgetServerCombatTarget();
  other.RecordServerCombatTarget(foe);
  wait(1);
  REQUIRE(cast().size() == 3);
  wait(1800);
  one.ForgetServerCombatTarget();
  one.RecordServerCombatTarget(foe);
  wait(1);
  REQUIRE(cast().size() == 3);
  world.SetTimerClock({});
  DoDisconnect(*fight.partOne, 0);
}

TEST_CASE("Only an effect that lasts and asks for a fight waits for one",
          "[SpellLanding]")
{
  using namespace server_scripts_test;
  espm::SPEL::EFIT item{};
  item.duration = 1800;
  const auto fights = LogCondition(289, 0x00, 1.f, 0);
  const auto peace = LogCondition(289, 0x00, 0.f, 0);
  const auto alive = LogCondition(46, 0x00, 0.f, 0);
  auto left = [&](std::vector<espm::ConditionRecord> conditions) {
    espm::SPEL::Effect effect;
    effect.effectItem = &item;
    effect.conditions = std::move(conditions);
    const auto waits = SpellLanding::WithoutFight(effect);
    return waits ? static_cast<int>(waits->conditions.size()) : -1;
  };
  REQUIRE(left({ fights }) == 0);
  REQUIRE(left({ alive, fights }) == 1);
  REQUIRE(left({ peace }) == -1);
  REQUIRE(left({ alive }) == -1);
  REQUIRE(left({ Ored(alive), fights }) == -1);
  item.duration = 0;
  REQUIRE(left({ fights }) == -1);
}

TEST_CASE("What a spell's script says is told to whoever cast it, and how "
          "somebody falls to their own game",
          "[Papyrus][SpellEffects][espm]")
{
  using namespace server_scripts_test;
  constexpr uint32_t kMessage = 0x170ef;
  auto scripts = EffectScript(
    kScriptedEffectScript,
    // Show waits for its answer, which no game gives here: it is last.
    { CallStatic("Utility", "SetIniFloat", "::NoneVar",
                 { Str("fInAirFallingCharGravityMult:Havok"), Float(0.25f) }),
      CallStatic("Game", "GetFormEx", "message", { Int(kMessage) }),
      CallMethod("Show", "message", "::NoneVar", { Float(3.f) }) },
    {}, { { "message", "Message" } });
  SpellFight fight(scripts);
  fight.partOne->CreateActor(0xff000004, { 50.f, 0.f, 0.f }, 0.f, 0x3c);
  auto& person = fight.World().GetFormAt<MpActor>(0xff000004);
  GiveStoredAppearance(person, NordAppearance());
  DoConnect(*fight.partOne, 1);
  fight.partOne->SetUserActor(1, person.GetFormId());
  REQUIRE(fight.World().GetMagicEffectScripts().CanRunWhole(kScriptedEffect));
  fight.partOne->Messages().clear();
  fight.Cast();
  fight.HitWithSpell(person.GetFormId());
  fight.partOne->Tick(); // sends the messages
  std::set<std::string> told;
  for (const auto& message : fight.partOne->Messages()) {
    if (message.j["t"] == MsgType::SpSnippet) {
      told.insert(std::to_string(message.userId) + " " +
                  message.j["function"].get<std::string>());
    }
  }
  REQUIRE(told == std::set<std::string>{ "0 Show", "1 SetINIFloat" });
  DoDisconnect(*fight.partOne, 1);
  DoDisconnect(*fight.partOne, 0);
}

// THORNSWOOD (Thornswood #8190). An actor's equipped hand must agree
// with the condition system even if its equipment changes mid-script.
TEST_CASE("A script reads each hand of a dual wielding actor",
          "[Papyrus][espm]")
{
  using namespace server_scripts_test;
  Server server(std::make_shared<MemoryScriptStorage>());
  auto& world = server.World();
  world.npcEnabled = true;
  world.npcAllowEssential = true;
  world.npcAllowCrimeFaction = true;
  world.npcSettings["Skyrim.esm"].spawnInInterior = true;
  auto& enemy = world.GetFormAt<MpActor>(0xb2821);
  auto& vm = world.GetPapyrusVm();
  auto actor = enemy.ToGameObject();
  auto itemType = [&](int32_t hand) {
    std::vector<VarValue> args{ VarValue(hand) };
    auto result = vm.CallMethod(actor.get(), "GetEquippedItemType", args);
    REQUIRE(result.GetType() == VarValue::kType_Integer);
    return static_cast<int32_t>(result);
  };
  Inventory::ExtraData right;
  right.worn_ = true;
  Inventory::ExtraData left;
  left.wornLeft = true;
  Equipment equipment;
  equipment.inv.entries.emplace_back(0x12eb7, 1, right); // sword
  equipment.inv.entries.emplace_back(0x1397e, 1, left); // dagger
  enemy.SetEquipment(equipment);
  CHECK(itemType(0) == 2);
  CHECK(itemType(1) == 1);
  CHECK(itemType(-1) == 0);
  CHECK(itemType(2) == 0);

  Equipment spell;
  spell.rightSpell = 0x12fcc;
  enemy.SetEquipment(spell);
  CHECK(itemType(0) == 0);
  CHECK(itemType(1) == 9);
}
