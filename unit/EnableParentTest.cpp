#include "FormCallbacks.h"
#include "MpChangeForms.h"
#include "MpObjectReference.h"
#include "TestUtils.hpp"
#include "WorldState.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <libespm/Loader.h>

espm::Loader& GetEspmLoader();
PartOne& GetPartOne();

// Thornswood #8917. A script switches references on and off, and everybody's
// game shows it: who is near, who comes later, and who stands by something
// that follows the switched one as its enable parent. All read from the five
// masters.
namespace enable_parent_test {
// Bleak Falls Barrow: TrapOilPool's torch light, placed initially disabled.
constexpr uint32_t kBarrow = 0x371de;
constexpr uint32_t kOilPool = 0x9b0e0;
constexpr uint32_t kOilPoolLight = 0xb8717;

// An XMarker placed off, with a door that follows it and an activator that is
// on when the marker is off (XESP's opposite flag), in one cell.
constexpr uint32_t kCell = 0x165a3;
constexpr uint32_t kMarker = 0x7ea95;
constexpr uint32_t kDoor = 0x7ea96;
constexpr uint32_t kOpposite = 0x9cbf8;

// Whiterun's house that is for sale: the marker of its living room, placed
// off, and a chest that follows it with no flag of its own.
constexpr uint32_t kHouse = 0x165a8;
constexpr uint32_t kLivingRoom = 0xc6e3b;
constexpr uint32_t kHouseChest = 0x102a59;

// Fort Snowhawk stands in two dresses, both behind one marker outdoors that
// is placed on. One chest follows it through a marker in its own cell, the
// other through two, the first of which is on when the one outdoors is off.
constexpr uint32_t kFort = 0x15276;
constexpr uint32_t kFortMarker = 0x83b34;
constexpr uint32_t kFortShown = 0x83b2d;
constexpr uint32_t kFortHidden = 0xd778f;
constexpr uint32_t kFortHiddenOutdoors = 0xd77b9;
constexpr uint32_t kShownChest = 0xd8919;
constexpr uint32_t kHiddenChest = 0x56bb9;

// A marker outdoors, placed off, and an activator placed off that follows it
// three cells away, so nobody at the one is near the other.
constexpr uint32_t kFarWorld = 0x3c;
constexpr uint32_t kFarMarker = 0x805e6;
constexpr uint32_t kFarChild = 0x6a064;

constexpr uint32_t kPerson = 0xff000000;
constexpr int32_t kProfile = 8917;

void AttachPlugins(WorldState& world)
{
  world.AttachEspm(&GetEspmLoader(),
                   [] { return FormCallbacks::DoNothing(); });
}

NiPoint3 PlacedAt(uint32_t formId)
{
  const auto placed = espm::Convert<espm::REFR>(
    GetEspmLoader().GetBrowser().LookupById(formId).rec);
  REQUIRE(placed);
  espm::CompressedFieldsCache cache;
  const auto loc = placed->GetData(cache).loc;
  REQUIRE(loc);
  return { loc->pos[0], loc->pos[1], loc->pos[2] };
}

struct Person
{
  Person(PartOne& p_, Networking::UserId userId_, uint32_t cell,
         const NiPoint3& pos)
    : p(p_)
    , userId(userId_)
  {
    DoConnect(p, userId);
    p.CreateActor(kPerson + userId, pos, 0.f, cell, kProfile + userId);
    p.SetUserActor(userId, kPerson + userId);
  }

  ~Person()
  {
    p.DestroyActor(kPerson + userId);
    DoDisconnect(p, userId);
  }

  MpActor& Actor()
  {
    return p.worldState.GetFormAt<MpActor>(kPerson + userId);
  }

  // The Enable and Disable calls this person's game was told to make on the
  // reference, in order.
  std::vector<std::string> Told(uint32_t refrId)
  {
    p.Tick(); // sends the messages
    std::vector<std::string> res;
    for (const auto& m : p.Messages()) {
      if (m.userId == userId && m.j["t"] == MsgType::SpSnippet &&
          m.j["selfId"] == refrId &&
          (m.j["function"] == "Enable" || m.j["function"] == "Disable")) {
        res.push_back(m.j["function"]);
      }
    }
    return res;
  }

  PartOne& p;
  Networking::UserId userId;
};

using Calls = std::vector<std::string>;

MpObjectReference& ByScript(WorldState& world, uint32_t formId)
{
  const auto form = world.LookupFormForScript(formId);
  REQUIRE(form);
  REQUIRE(form->AsObjectReference());
  return *form->AsObjectReference();
}

void StreamAround(WorldState& world, uint32_t cell, uint32_t formId)
{
  const auto at = PlacedAt(formId);
  world.GetNeighborsByPosition(cell, static_cast<int16_t>(at.x / 4096),
                               static_cast<int16_t>(at.y / 4096));
}

bool Off(WorldState& world, uint32_t formId)
{
  const auto form = world.LookupFormByIdNoLoad(formId);
  REQUIRE(form);
  return form->AsObjectReference()->IsDisabled();
}

TEST_CASE("The records the enable parent tests read say what they assume",
          "[EnableParent][espm]")
{
  const auto read = [](uint32_t formId) {
    const auto placed = espm::Convert<espm::REFR>(
      GetEspmLoader().GetBrowser().LookupById(formId).rec);
    REQUIRE(placed);
    espm::CompressedFieldsCache cache;
    return placed->GetData(cache);
  };
  CHECK(read(kDoor).enableParentId == kMarker);
  CHECK_FALSE(read(kDoor).enableParentOpposite);
  CHECK(read(kOpposite).enableParentId == kMarker);
  CHECK(read(kOpposite).enableParentOpposite);
  CHECK(read(kFarChild).enableParentId == kFarMarker);
  CHECK(read(kOilPool).enableParentId == 0);
  CHECK(read(kHouseChest).enableParentId == kLivingRoom);
  CHECK(read(kShownChest).enableParentId == kFortShown);
  CHECK(read(kFortShown).enableParentId == kFortMarker);
  CHECK(read(kHiddenChest).enableParentId == kFortHidden);
  CHECK(read(kFortHidden).enableParentId == kFortHiddenOutdoors);
  CHECK(read(kFortHiddenOutdoors).enableParentId == kFortMarker);
  CHECK(read(kFortHiddenOutdoors).enableParentOpposite);

  // None of these says by itself that it is off.
  for (const uint32_t formId :
       { kDoor, kHouseChest, kShownChest, kFortShown, kHiddenChest,
         kFortHidden, kFortHiddenOutdoors, kFortMarker }) {
    const auto rec = GetEspmLoader().GetBrowser().LookupById(formId).rec;
    CHECK((rec->GetFlags() & 0x800) == 0);
  }
}

TEST_CASE("A script's Enable on a reference placed off reaches who is near",
          "[EnableParent][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  Person person(p, 0, kBarrow, PlacedAt(kOilPoolLight));
  PapyrusObjectReference papyrus;
  const auto pool =
    p.worldState.GetFormAt<MpObjectReference>(kOilPool).ToVarValue();
  const auto light = papyrus.GetLinkedRef(pool, {});
  REQUIRE(GetFormPtr<MpObjectReference>(light));
  p.Messages().clear();

  SECTION("Enable and Disable")
  {
    papyrus.Enable(light, { VarValue(false) });
    CHECK(person.Told(kOilPoolLight) == Calls{ "Enable" });
    papyrus.Disable(light, { VarValue(false) });
    CHECK(person.Told(kOilPoolLight) == Calls{ "Enable", "Disable" });
  }
  SECTION("EnableNoWait and DisableNoWait, which did nothing")
  {
    papyrus.EnableNoWait(light, { VarValue(false) });
    CHECK_FALSE(Off(p.worldState, kOilPoolLight));
    papyrus.DisableNoWait(light, { VarValue(false) });
    CHECK(Off(p.worldState, kOilPoolLight));
    CHECK(person.Told(kOilPoolLight) == Calls{ "Enable", "Disable" });
  }
}

TEST_CASE("A plugin reference a script switched off before a restart is off "
          "for who comes after it",
          "[EnableParent][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    AttachPlugins(world);
    auto& pool = world.GetFormAt<MpObjectReference>(kOilPool);
    pool.Disable();
    saved = ThroughSave(pool.GetChangeForm());
  }
  REQUIRE(saved.isDisabled);

  PartOne& p = GetPartOne();
  p.worldState.LoadChangeForm(saved, FormCallbacks::DoNothing());
  p.Messages().clear();
  Person person(p, 0, kBarrow, PlacedAt(kOilPool));
  bool sentOff = false;
  for (const auto& m : p.Messages()) {
    sentOff = sentOff ||
      (m.userId == 0 && m.j["t"] == MsgType::CreateActor &&
       m.j.value("refrId", 0ull) == kOilPool &&
       m.j["props"].value("isDisabled", false));
  }
  CHECK(sentOff);
}

TEST_CASE("A marker is made for a script that names it, and for nobody else",
          "[EnableParent][WorldState][espm]")
{
  WorldState world;
  AttachPlugins(world);
  StreamAround(world, kCell, kMarker);
  CHECK_FALSE(world.LookupFormByIdNoLoad(kMarker));
  CHECK_FALSE(world.LookupFormById(kMarker));

  auto& marker = ByScript(world, kMarker);
  CHECK(marker.GetBaseType() == "STAT");
  CHECK(marker.IsDisabled());
}

TEST_CASE("What follows an enable parent goes on and off with it",
          "[EnableParent][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  auto& world = p.worldState;
  Person person(p, 0, kCell, PlacedAt(kMarker));
  PapyrusObjectReference papyrus;
  auto& marker = ByScript(world, kMarker);
  const auto self = marker.ToVarValue();

  // As the plugins place them: nothing has been switched, so nothing is said.
  CHECK(marker.IsDisabled());
  CHECK_FALSE(world.LookupFormByIdNoLoad(kDoor));
  CHECK_FALSE(world.LookupFormByIdNoLoad(kOpposite));
  CHECK(person.Told(kMarker) == Calls{});

  papyrus.Enable(self, {});
  CHECK(person.Told(kMarker) == Calls{ "Enable" });
  CHECK_FALSE(Off(world, kDoor));
  CHECK_FALSE(world.LookupFormByIdNoLoad(kOpposite));

  // The door goes off with it; the activator left out of the cell comes on.
  papyrus.Disable(self, {});
  CHECK(person.Told(kMarker) == Calls{ "Enable", "Disable" });
  CHECK(Off(world, kDoor));
  CHECK_FALSE(Off(world, kOpposite));

  papyrus.Enable(self, {});
  CHECK_FALSE(Off(world, kDoor));
  CHECK(Off(world, kOpposite));

  // The games cascade the parent's switch themselves, and refuse one of a
  // child, so none is sent.
  CHECK(person.Told(kDoor) == Calls{});
  CHECK(person.Told(kOpposite) == Calls{});

  // Somebody who comes later is told how the marker stands.
  Person later(p, 1, kCell, PlacedAt(kMarker));
  CHECK(later.Told(kMarker) == Calls{ "Enable" });
}

TEST_CASE("An enable parent's switch reaches who stands by what follows it, "
          "however far from the parent",
          "[EnableParent][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  auto& world = p.worldState;
  Person person(p, 0, kFarWorld, PlacedAt(kFarChild));
  auto& marker = ByScript(world, kFarMarker);
  REQUIRE(marker.IsDisabled());
  REQUIRE_FALSE(world.LookupFormByIdNoLoad(kFarChild));
  const auto& listeners = marker.GetActorListeners();
  REQUIRE(std::find(listeners.begin(), listeners.end(), &person.Actor()) ==
          listeners.end());
  p.Messages().clear();

  PapyrusObjectReference().Enable(marker.ToVarValue(), {});
  CHECK(person.Told(kFarMarker) == Calls{ "Enable" });
  CHECK_FALSE(Off(world, kFarChild));
}

TEST_CASE("An enable parent stays as a script left it over a restart",
          "[EnableParent][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    AttachPlugins(world);
    auto& marker = ByScript(world, kFarMarker);
    marker.Enable();
    saved = ThroughSave(marker.GetChangeForm());
  }
  REQUIRE_FALSE(saved.isDisabled);

  PartOne& p = GetPartOne();
  p.worldState.LoadChangeForm(saved, FormCallbacks::DoNothing());
  p.Messages().clear();
  Person person(p, 0, kFarWorld, PlacedAt(kFarChild));
  CHECK_FALSE(Off(p.worldState, kFarMarker));
  CHECK_FALSE(Off(p.worldState, kFarChild));
  CHECK(person.Told(kFarMarker) == Calls{ "Enable" });
}

TEST_CASE(
  "What follows a parent placed off is off, though its own record does "
  "not say so",
  "[EnableParent][Hidden][espm]")
{
  WorldState world;
  AttachPlugins(world);
  CHECK(world.IsPlacedDisabled(kLivingRoom));
  CHECK(world.IsPlacedDisabled(kHouseChest));
  CHECK(world.IsDisabledNow(kHouseChest));
  CHECK_FALSE(world.IsPlacedDisabled(kShownChest));
  CHECK(world.IsPlacedDisabled(kHiddenChest));

  StreamAround(world, kHouse, kHouseChest);
  CHECK_FALSE(world.LookupFormByIdNoLoad(kHouseChest));
  REQUIRE(world.LookupFormById(kHouseChest));
  CHECK(Off(world, kHouseChest));

  ByScript(world, kLivingRoom).Enable();
  CHECK_FALSE(Off(world, kHouseChest));
  CHECK(world.IsPlacedDisabled(kHouseChest));
}

TEST_CASE("A save from before the server read enable parents does not show "
          "what its parent hides",
          "[EnableParent][Hidden][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    AttachPlugins(world);
    ByScript(world, kLivingRoom).Enable();
    saved = ThroughSave(
      world.GetFormAt<MpObjectReference>(kHouseChest).GetChangeForm());
  }
  REQUIRE_FALSE(saved.isDisabled);

  WorldState world;
  AttachPlugins(world);
  world.LoadChangeForm(saved, FormCallbacks::DoNothing());
  CHECK(world.IsDisabledNow(kHouseChest));
  StreamAround(world, kHouse, kHouseChest);
  CHECK(Off(world, kHouseChest));

  ByScript(world, kLivingRoom).Enable();
  CHECK_FALSE(Off(world, kHouseChest));
}

TEST_CASE("A switch goes down a chain of enable parents, through those the "
          "server does not make",
          "[EnableParent][Hidden][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  auto& world = p.worldState;
  Person person(p, 0, kFort, PlacedAt(kHiddenChest));
  REQUIRE(world.LookupFormByIdNoLoad(kShownChest));
  CHECK_FALSE(Off(world, kShownChest));
  CHECK_FALSE(world.LookupFormByIdNoLoad(kHiddenChest));
  CHECK_FALSE(world.LookupFormByIdNoLoad(kFortHidden));

  PapyrusObjectReference papyrus;
  const auto marker = ByScript(world, kFortMarker).ToVarValue();
  papyrus.Disable(marker, {});
  CHECK(Off(world, kShownChest));
  REQUIRE(world.LookupFormByIdNoLoad(kHiddenChest));
  CHECK_FALSE(Off(world, kHiddenChest));
  CHECK_FALSE(world.LookupFormByIdNoLoad(kFortHidden));

  papyrus.Enable(marker, {});
  CHECK_FALSE(Off(world, kShownChest));
  CHECK(Off(world, kHiddenChest));

  // One that is made only now stands as the others do.
  papyrus.Disable(marker, {});
  CHECK_FALSE(ByScript(world, kFortHidden).IsDisabled());
  CHECK(ByScript(world, kFortShown).IsDisabled());

  // The one outdoors is not near, and its switch is what every game follows.
  CHECK(person.Told(kFortMarker) == Calls{ "Disable", "Enable", "Disable" });
  Person later(p, 1, kFort, PlacedAt(kHiddenChest));
  CHECK(later.Told(kFortMarker) == Calls{ "Disable" });
  for (const uint32_t formId : { kFortShown, kFortHidden, kFortHiddenOutdoors,
                                 kShownChest, kHiddenChest }) {
    CHECK(person.Told(formId) == Calls{});
    CHECK(later.Told(formId) == Calls{});
  }
}

TEST_CASE("A marker switched before a restart has what follows it down the "
          "chain on after it",
          "[EnableParent][Hidden][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    AttachPlugins(world);
    auto& marker = ByScript(world, kFortMarker);
    marker.Disable();
    saved = ThroughSave(marker.GetChangeForm());
  }
  WorldState world;
  AttachPlugins(world);
  world.LoadChangeForm(saved, FormCallbacks::DoNothing());
  CHECK(world.IsDisabledNow(kShownChest));
  CHECK_FALSE(world.IsDisabledNow(kHiddenChest));
  StreamAround(world, kFort, kHiddenChest);
  CHECK(Off(world, kShownChest));
  CHECK_FALSE(Off(world, kHiddenChest));
}

TEST_CASE("A script cannot switch what follows an enable parent by itself",
          "[EnableParent][Hidden][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  auto& world = p.worldState;
  Person person(p, 0, kFort, PlacedAt(kShownChest));
  const auto chest =
    world.GetFormAt<MpObjectReference>(kShownChest).ToVarValue();
  PapyrusObjectReference papyrus;
  papyrus.Disable(chest, {});
  CHECK_FALSE(Off(world, kShownChest));
  CHECK(person.Told(kShownChest) == Calls{});
}

TEST_CASE("GetLinkedRef gives the link of the keyword it is asked for",
          "[EnableParent][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  PapyrusObjectReference papyrus;

  // A door the server makes that links to one reference with no keyword and
  // to another under a keyword.
  size_t tried = 0;
  for (const auto& record : br.GetDistinctRecordsByType("REFR")) {
    const auto placed = espm::Convert<espm::REFR>(record.rec);
    if (!placed || (placed->GetFlags() & 0x820)) {
      continue;
    }
    const auto links = placed->GetData(cache).linkedRefs;
    if (links.size() != 2 || (links[0].first == 0) == (links[1].first == 0) ||
        links[0].second == links[1].second) {
      continue;
    }
    const auto& plain = links[0].first ? links[1] : links[0];
    const auto& keyed = links[0].first ? links[0] : links[1];
    const uint32_t plainId = record.ToGlobalId(plain.second);
    const uint32_t keyedId = record.ToGlobalId(keyed.second);
    if (br.LookupById(plainId).rec->GetType() != "REFR" ||
        br.LookupById(keyedId).rec->GetType() != "REFR") {
      continue;
    }
    const auto form =
      p.worldState.LookupFormForScript(record.ToGlobalId(placed->GetId()));
    if (!form) {
      continue;
    }
    const auto self = form->AsObjectReference()->ToVarValue();
    const VarValue keyword(std::make_shared<EspmGameObject>(
      br.LookupById(record.ToGlobalId(keyed.first))));
    const auto got =
      GetFormPtr<MpObjectReference>(papyrus.GetLinkedRef(self, {}));
    const auto gotKeyed =
      GetFormPtr<MpObjectReference>(papyrus.GetLinkedRef(self, { keyword }));
    REQUIRE(got);
    CHECK(got->GetFormId() == plainId);
    REQUIRE(gotKeyed);
    CHECK(gotKeyed->GetFormId() == keyedId);
    if (++tried == 5) {
      break;
    }
  }
  REQUIRE(tried > 0);
}
}
