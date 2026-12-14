#include "OpenContainerMessage.h"
#include "TestUtils.hpp"
#include "script_classes/PapyrusObjectReference.h"

PartOne& GetPartOne();

/*
  THORNSWOOD (Thornswood #9072, upstream issue 1609). A crafting table that a
  script blocked with BlockActivation cannot be used.

  Upstream's client let Skyrim run a press on furniture straight away and
  only told the server after, so the server's block came too late: the
  crafting menu was already open. Since Thornswood #6621 every piece of
  furniture waits for the server (objectReferenceEx.ts, dealWithRef and
  dealWithPlacedRefs; misc/tests/node/test_furniture_single_activation.js
  checks that side), and the server only answers a press it carries out
  (MpObjectReference::Activate skips ProcessActivateNormal while the
  reference is blocked). These cases hold the server's half: a blocked bench
  sends no answer, opens no stock and takes no occupant, and Papyrus keeps
  its two ways back in, BlockActivation(false) and Activate(akActivator,
  true).
*/
namespace {
constexpr uint32_t kPerson = 0xff000900;
constexpr uint32_t kBench = 0xff000902;
// Skyrim.esm's Skyforge base, a crafting forge ("Loads Furniture" in
// EspmTest checks its CraftingSmithingForge keyword).
constexpr uint32_t kForgeBase = 0xbbcf1;

struct Bench
{
  PartOne& p;
  MpActor& person;
  MpObjectReference& bench;
};

Bench PersonAtBench()
{
  auto& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(kPerson, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, kPerson);
  p.worldState.AddForm(
    std::make_unique<MpObjectReference>(
      LocationalData{ { 0, 0, 0 }, {}, FormDesc::Tamriel() },
      p.CreateFormCallbacks(), kForgeBase, "FURN"),
    kBench);
  auto& person = p.worldState.GetFormAt<MpActor>(kPerson);
  auto& bench = p.worldState.GetFormAt<MpObjectReference>(kBench);

  // The stock a bench in a building takes from (Thornswood #3159). It opens
  // only when the bench is taken.
  person.SetBenchStock(MpActor::BenchStock{
    kBench, { ToUnderlying(Constants::kBarrelInWhiterun) } });

  p.Tick();
  p.Messages().clear();
  return { p, person, bench };
}

// The press a client sends: the person's own E on the bench.
void Press(PartOne& p)
{
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::Activate },
                            { "data",
                              { { "caster", 0x14 },
                                { "target", kBench },
                                { "isSecondActivation", false } } } });
}

// Whether the server told the person's client to use the bench.
bool BenchOpened(PartOne& p)
{
  for (auto& m : p.Messages()) {
    auto open = dynamic_cast<OpenContainerMessage*>(m.message.get());
    if (m.userId == 0 && open && open->target == kBench) {
      return true;
    }
  }
  return false;
}

void Block(MpObjectReference& bench, bool block)
{
  PapyrusObjectReference().BlockActivation(bench.ToVarValue(),
                                           { VarValue(block) });
}
}

TEST_CASE("A crafting table a script blocked cannot be used (Thornswood "
          "#9072)",
          "[BlockedFurniture][PartOne][espm]")
{
  auto [p, person, bench] = PersonAtBench();

  Block(bench, true);
  REQUIRE(bench.IsActivationBlocked());

  Press(p);
  REQUIRE(!BenchOpened(p));
  REQUIRE(person.GetBenchStock());
  REQUIRE(!person.GetBenchStock()->open);
  REQUIRE(person.GetOpenBenchStock(kBench).empty());

  // A second press is refused the same way: the first took nothing.
  p.Messages().clear();
  Press(p);
  REQUIRE(!BenchOpened(p));
  REQUIRE(!person.GetBenchStock()->open);
}

TEST_CASE("A crafting table opens again once the script unblocks it "
          "(Thornswood #9072)",
          "[BlockedFurniture][PartOne][espm]")
{
  auto [p, person, bench] = PersonAtBench();

  Block(bench, true);
  Press(p);
  REQUIRE(!BenchOpened(p));

  Block(bench, false);
  REQUIRE(!bench.IsActivationBlocked());
  p.Messages().clear();
  Press(p);
  REQUIRE(BenchOpened(p));
  REQUIRE(person.GetBenchStock()->open);
}

TEST_CASE("A script's own Activate with default processing only still "
          "seats the person at a blocked crafting table (Thornswood #9072)",
          "[BlockedFurniture][PartOne][espm]")
{
  // Papyrus's way for a script that blocked a reference to let one press
  // through after its OnActivate has decided: Activate(akActivator, true).
  auto [p, person, bench] = PersonAtBench();

  Block(bench, true);
  PapyrusObjectReference().Activate(bench.ToVarValue(),
                                    { person.ToVarValue(), VarValue(true) });
  REQUIRE(BenchOpened(p));
  REQUIRE(person.GetBenchStock()->open);
  REQUIRE(bench.IsActivationBlocked());
}
