#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActionListener.h"
#include "MpObjectReference.h"
#include "papyrus-vm/Structures.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include <limits>

using Catch::Matchers::ContainsSubstring;

extern espm::Loader& GetEspmLoader();

namespace {

class TestReference : public MpObjectReference
{
public:
  TestReference(const LocationalData& locationalData,
                const FormCallbacks& callbacks, uint32_t baseId,
                std::string baseType,
                std::optional<NiPoint3> primitiveBoundsDiv2 = std::nullopt)
    : MpObjectReference(locationalData, callbacks, baseId, baseType,
                        primitiveBoundsDiv2)
  {
  }

  void SendPapyrusEvent(const char* eventName,
                        const VarValue* arguments = nullptr,
                        size_t argumentsCount = 0,
                        MpActor* eventActor = nullptr) override
  {
    events.push_back(eventName);
    return MpObjectReference::SendPapyrusEvent(eventName, arguments,
                                               argumentsCount, eventActor);
  }

  std::vector<std::string> events;
};

TestReference& CreateMpObjectReference(WorldState& worldState, uint32_t id)
{
  auto refr = std::make_unique<TestReference>(
    LocationalData(), FormCallbacks::DoNothing(), 0, "CONT");
  worldState.AddForm(std::move(refr), id);
  return worldState.GetFormAt<TestReference>(id);
}
TestReference& CreateMpObjectReference(PartOne& partOne, uint32_t id)
{
  return CreateMpObjectReference(partOne.worldState, id);
}

auto GetDummyMessageData()
{
  static uint8_t unparsed[] = { Networking::MinPacketId, '{', '}' };

  RawMessageData data;
  data.userId = 1;
  data.unparsed = unparsed;
  data.unparsedLength = std::size(unparsed);
  return data;
};
}

// Thornswood #10116. An update restored without its visitor must not
// treat the absent target as being within arm's reach.
TEST_CASE("An absent target is farther away than one beside the caller",
          "[Papyrus][ObjectReference][10116]")
{
  PartOne server;
  auto& source = CreateMpObjectReference(server, 0xff000000);
  auto& target = CreateMpObjectReference(server, 0xff000001);
  PapyrusObjectReference papyrus;
  auto distance = [&](VarValue other) {
    return static_cast<double>(
      papyrus.GetDistance(source.ToVarValue(), { other }));
  };
  CHECK(distance(VarValue::None()) == 1'000'000'000.0);
  CHECK(distance(target.ToVarValue()) == 0.0);
  target.SetPos({ 3, 4, 0 });
  CHECK(distance(target.ToVarValue()) == 5.0);
}

TEST_CASE("IsEnabled reports the reference's server state",
          "[Papyrus][ObjectReference][8771]")
{
  PartOne p;
  auto& ref = CreateMpObjectReference(p, 0xff000000);
  PapyrusObjectReference papyrus;
  CHECK(papyrus.IsEnabled(ref.ToVarValue(), {}) == VarValue(true));
  ref.Disable();
  CHECK(papyrus.IsEnabled(ref.ToVarValue(), {}) == VarValue(false));
  ref.Enable();
  CHECK(papyrus.IsEnabled(ref.ToVarValue(), {}) == VarValue(true));
  CHECK(papyrus.IsEnabled(VarValue::None(), {}) == VarValue(false));
}

TEST_CASE("PlayAnimation keeps the reference's last animation for the "
          "server to read",
          "[Papyrus][ObjectReference][9536]")
{
  PartOne p;
  auto& ref = CreateMpObjectReference(p, 0xff000000);
  PapyrusObjectReference papyrus;
  CHECK_FALSE(ref.GetLastAnimation().has_value());
  papyrus.PlayAnimation(ref.ToVarValue(), { VarValue("open") });
  REQUIRE(ref.GetLastAnimation().has_value());
  CHECK(*ref.GetLastAnimation() == "open");
  papyrus.PlayAnimation(ref.ToVarValue(), { VarValue("close") });
  CHECK(*ref.GetLastAnimation() == "close");
}

TEST_CASE("GetItemCount/AddItem", "[Papyrus][ObjectReference][espm]")
{
  PartOne p;

  CreateMpObjectReference(p, 0xff000000);

  EspmGameObject ironSword(GetEspmLoader().GetBrowser().LookupById(0x12eb7));
  auto& refr = p.worldState.GetFormAt<MpObjectReference>(0xff000000);

  auto item = VarValue(&ironSword);

  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(0));

  refr.AddItem(0x12eb7, 10);
  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(10));
}

TEST_CASE("GetItemCount and GetAllItemsCount never wrap past an Int",
          "[Papyrus][ObjectReference][espm][Thornswood8355]")
{
  // Thornswood #8355. Two full stacks of one item: their sum passes what a
  // Papyrus Int holds, and a cast wrapped it to a negative number.
  PartOne p;
  CreateMpObjectReference(p, 0xff000000);
  EspmGameObject ironSword(GetEspmLoader().GetBrowser().LookupById(0x12eb7));
  auto& refr = p.worldState.GetFormAt<MpObjectReference>(0xff000000);
  auto item = VarValue(&ironSword);
  constexpr auto kMost = std::numeric_limits<uint32_t>::max();
  constexpr auto kMostInt = std::numeric_limits<int32_t>::max();

  Inventory::Entry named(0x12eb7, kMost);
  named.name = "Old Sword";
  refr.AddItems({ { 0x12eb7, kMost }, named });
  REQUIRE(refr.GetInventory().GetItemCount(0x12eb7) == 2ull * kMost);

  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(kMostInt));
  REQUIRE(PapyrusObjectReference().GetAllItemsCount(refr.ToVarValue(), {}) ==
          VarValue(kMostInt));

  // A count an Int holds is read as it is.
  refr.RemoveAllItems();
  refr.AddItem(0x12eb7, 2);
  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(2));
  REQUIRE(PapyrusObjectReference().GetAllItemsCount(refr.ToVarValue(), {}) ==
          VarValue(2));
}

TEST_CASE("RemoveItem of all takes two full stacks of one item",
          "[Papyrus][ObjectReference][espm][Thornswood8355]")
{
  // Thornswood #8355. All of two full plain stacks (FromJson keeps both) is
  // more than one entry holds; it was asked for as the wrapped sum,
  // 4294967294, which left one behind.
  PartOne p;
  CreateMpObjectReference(p, 0xff000000);
  EspmGameObject ironSword(GetEspmLoader().GetBrowser().LookupById(0x12eb7));
  auto& refr = p.worldState.GetFormAt<MpObjectReference>(0xff000000);
  auto item = VarValue(&ironSword);
  constexpr auto kMost = std::numeric_limits<uint32_t>::max();

  Inventory pack;
  pack.entries = { { 0x12eb7, kMost }, { 0x12eb7, kMost } };
  refr.SetInventory(pack);
  REQUIRE(refr.GetInventory().GetItemCount(0x12eb7) == 2ull * kMost);

  PapyrusObjectReference().RemoveItem(
    refr.ToVarValue(),
    { item, VarValue(-1), VarValue(true), VarValue::None() });

  REQUIRE(refr.GetInventory().GetItemCount(0x12eb7) == 0);
}

TEST_CASE("RemoveItem takes from a plain and a named stack of one item",
          "[Papyrus][ObjectReference][espm][Thornswood8390]")
{
  // Thornswood #8390. RemoveItem counted the named stack but asked only the
  // plain one for the whole count, so these removals were refused and
  // nothing was taken.
  PartOne p;
  CreateMpObjectReference(p, 0xff000000);
  CreateMpObjectReference(p, 0xff000001);
  EspmGameObject ironSword(GetEspmLoader().GetBrowser().LookupById(0x12eb7));
  auto& refr = p.worldState.GetFormAt<MpObjectReference>(0xff000000);
  auto& refr2 = p.worldState.GetFormAt<MpObjectReference>(0xff000001);
  auto item = VarValue(&ironSword);

  Inventory::Entry named(0x12eb7, 5);
  named.name = "Old Sword";
  refr.AddItems({ { 0x12eb7, 3 }, named });
  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(8));

  // Five: all three plain, then two of the named stack.
  PapyrusObjectReference().RemoveItem(
    refr.ToVarValue(),
    { item, VarValue(5), VarValue(true), VarValue::None() });
  auto namedLeft = named;
  namedLeft.count = 3;
  REQUIRE(refr.GetInventory().entries ==
          std::vector<Inventory::Entry>{ namedLeft });

  // All of what is left goes to the other reference, its name kept.
  PapyrusObjectReference().RemoveItem(
    refr.ToVarValue(),
    { item, VarValue(-1), VarValue(true), refr2.ToVarValue() });
  REQUIRE(refr.GetInventory().GetItemCount(0x12eb7) == 0);
  REQUIRE(refr2.GetInventory().entries ==
          std::vector<Inventory::Entry>{ namedLeft });
}

TEST_CASE("RemoveItem", "[Papyrus][ObjectReference][espm]")
{
  PartOne p;

  CreateMpObjectReference(p, 0xff000000);
  CreateMpObjectReference(p, 0xff000001);

  EspmGameObject ironSword(GetEspmLoader().GetBrowser().LookupById(0x12eb7));
  auto& refr = p.worldState.GetFormAt<MpObjectReference>(0xff000000);
  auto& refr2 = p.worldState.GetFormAt<MpObjectReference>(0xff000001);

  auto item = VarValue(&ironSword);

  refr.AddItem(0x12eb7, 10);
  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(10));

  PapyrusObjectReference().RemoveItem(
    refr.ToVarValue(),
    { item, VarValue(5), VarValue(true), VarValue::None() });

  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(5));

  PapyrusObjectReference().RemoveItem(
    refr.ToVarValue(),
    { item, VarValue(-1), VarValue(true), refr2.ToVarValue() });

  REQUIRE(PapyrusObjectReference().GetItemCount(refr.ToVarValue(), { item }) ==
          VarValue(0));

  REQUIRE(PapyrusObjectReference().GetItemCount(refr2.ToVarValue(),
                                                { item }) == VarValue(5));
}

TEST_CASE("RemoveItems gives the target every entry, one of which stacks",
          "[ObjectReference]")
{
  PartOne p;
  auto& source = CreateMpObjectReference(p, 0xff000000);
  auto& target = CreateMpObjectReference(p, 0xff000001);
  source.AddItems({ { 0xa, 1 }, { 0xb, 1 }, { 0xc, 1 } });
  target.AddItem(0xa, 1);

  source.RemoveItems({ { 0xa, 1 }, { 0xb, 1 }, { 0xc, 1 } }, &target);

  REQUIRE(source.GetInventory().IsEmpty());
  REQUIRE(target.GetInventory().GetItemCount(0xa) == 2);
  REQUIRE(target.GetInventory().GetItemCount(0xb) == 1);
  REQUIRE(target.GetInventory().GetItemCount(0xc) == 1);
}

TEST_CASE("RemoveItems to a target that can't take them leaves both as they "
          "were",
          "[ObjectReference]")
{
  constexpr uint32_t kMax = std::numeric_limits<uint32_t>::max();
  PartOne p;
  auto& source = CreateMpObjectReference(p, 0xff000000);
  auto& target = CreateMpObjectReference(p, 0xff000001);
  source.AddItems({ { 0xa, 5 }, { 0xb, 1 } });
  target.AddItem(0xa, kMax - 1);
  const auto sourceBefore = source.GetInventory();
  const auto targetBefore = target.GetInventory();

  REQUIRE_THROWS_WITH(source.RemoveItems({ { 0xb, 1 }, { 0xa, 5 } }, &target),
                      ContainsSubstring("a stack would pass its limit"));

  REQUIRE(source.GetInventory() == sourceBefore);
  REQUIRE(target.GetInventory() == targetBefore);
}

TEST_CASE("GetAnimationVariableBool", "[Papyrus][ObjectReference][espm]")
{

  PartOne p;

  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  DoConnect(p, 1);
  p.SetUserActor(1, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  REQUIRE(PapyrusObjectReference().GetAnimationVariableBool(
            ac.ToVarValue(), { VarValue("bInJumpState") }) == VarValue(false));

  UpdateMovementMessage msg;
  msg.idx = 0;
  msg.data.pos = { 0, 0, 0 };
  msg.data.rot = { 0, 0, 0 };
  msg.data.isInJumpState = true;
  msg.data.isWeapDrawn = false;
  msg.data.isBlocking = false;
  msg.data.worldOrCell = 0x3c;
  msg.data.runMode = "Standing";
  p.GetActionListener().OnUpdateMovement(GetDummyMessageData(), msg);

  REQUIRE(PapyrusObjectReference().GetAnimationVariableBool(
            ac.ToVarValue(), { VarValue("bInJumpState") }) == VarValue(true));
}

TEST_CASE("PushActorAway runs in the pushed person's own game",
          "[Papyrus][ObjectReference][espm]")
{
  PartOne p;
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.CreateActor(0xff000001, { 0, 0, 0 }, 0, 0x3c);
  DoConnect(p, 1);
  p.SetUserActor(1, 0xff000000);
  auto& person = p.worldState.GetFormAt<MpActor>(0xff000000);
  auto& giant = p.worldState.GetFormAt<MpActor>(0xff000001);
  const auto pushes = [&] {
    p.Tick();
    std::vector<nlohmann::json> found;
    for (const auto& m : p.Messages()) {
      if (m.j["t"] == MsgType::SpSnippet &&
          m.j["function"] == "PushActorAway") {
        CHECK(m.userId == 1);
        found.push_back(m.j);
      }
    }
    p.Messages().clear();
    return found;
  };
  pushes();

  PapyrusObjectReference().PushActorAway(
    person.ToVarValue(), { person.ToVarValue(), VarValue(0.f) });
  auto sent = pushes();
  REQUIRE(sent.size() == 1);
  CHECK(sent[0]["class"] == "ObjectReference");
  CHECK(sent[0]["selfId"] == 0x14);
  CHECK(sent[0]["arguments"][0]["formId"] == 0x14);
  CHECK(sent[0]["arguments"][0]["type"] == "Actor");

  // Nobody's own character has no game to fall in.
  PapyrusObjectReference().PushActorAway(
    person.ToVarValue(), { giant.ToVarValue(), VarValue(0.f) });
  CHECK(pushes().empty());

  CHECK_THROWS(PapyrusObjectReference().PushActorAway(person.ToVarValue(),
                                                      { person.ToVarValue() }));
}

TEST_CASE("IsSprinting follows accepted ordered movement",
          "[Papyrus][ObjectReference][MovementValidation]")
{
  PartOne p;
  AttachSkyrimFiles(p);
  constexpr uint32_t kActorId = 0xff000000;
  p.CreateActor(kActorId, { 0, 0, 0 }, 0, 0x3c);
  auto& actor = p.worldState.GetFormAt<MpActor>(kActorId);
  DoConnect(p, 0);
  p.SetUserActor(0, kActorId);

  auto isSprinting = [&](const char* name = "IsSprinting") {
    return PapyrusObjectReference().GetAnimationVariableBool(
             actor.ToVarValue(), { VarValue(name) }) == VarValue(true);
  };
  auto move = [&](const char* mode, std::optional<uint32_t> seq,
                  std::optional<uint32_t> teleportSeq,
                  NiPoint3 pos = { 1, 0, 0 }) {
    auto j = jMovement;
    j["idx"] = actor.GetIdx();
    j["data"]["runMode"] = mode;
    j["data"]["pos"] = { pos.x, pos.y, pos.z };
    if (seq) {
      j["data"]["moveSeq"] = *seq;
    }
    if (teleportSeq) {
      j["data"]["teleportSeq"] = *teleportSeq;
    }
    DoMessage(p, 0, j);
  };

  CHECK_FALSE(isSprinting());
  move("Running", 1, 0);
  CHECK_FALSE(isSprinting());
  move("Sprinting", 3, 0);
  CHECK(isSprinting());
  CHECK(isSprinting("issprinting"));
  move("Standing", 2, 0);
  move("Standing", 3, 0);
  move("Standing", std::nullopt, 0);
  CHECK(isSprinting());

  move("Standing", 4, 0);
  CHECK_FALSE(isSprinting());
  move("Sprinting", 5, 0, { 9000, 0, 0 });
  CHECK_FALSE(isSprinting());
  REQUIRE_FALSE(p.Messages().empty());
  REQUIRE(p.Messages().back().j["t"] == MsgType::Teleport2);
  const auto corrected = p.Messages().back().j["teleportSeq"].get<uint32_t>();
  move("Sprinting", 6, 0);
  CHECK_FALSE(isSprinting());
  move("Sprinting", 6, corrected);
  CHECK(isSprinting());

  p.Messages().clear();
  actor.Teleport({ { 10, 0, 0 }, { 0, 0, 0 }, FormDesc::Tamriel() });
  CHECK_FALSE(isSprinting());
  REQUIRE_FALSE(p.Messages().empty());
  REQUIRE(p.Messages().back().j["t"] == MsgType::Teleport);
  const auto teleported = p.Messages().back().j["teleportSeq"].get<uint32_t>();
  move("Sprinting", 7, corrected);
  CHECK_FALSE(isSprinting());
  move("Sprinting", 7, std::nullopt, { 10, 0, 0 });
  CHECK_FALSE(isSprinting());
  move("Sprinting", 8, teleported, { 10, 0, 0 });
  CHECK(isSprinting());

  actor.Disable();
  CHECK_FALSE(isSprinting());
  move("Sprinting", 9, teleported, { 10, 0, 0 });
  CHECK_FALSE(isSprinting());
  actor.Enable();
  move("Sprinting", 10, teleported, { 10, 0, 0 });
  CHECK(isSprinting());

  DoDisconnect(p, 0);
  CHECK_FALSE(isSprinting());
  DoConnect(p, 0);
  p.SetUserActor(0, kActorId);
  CHECK_FALSE(isSprinting());
  move("Sprinting", 1, 0, { 10, 0, 0 });
  CHECK(isSprinting());
  actor.Kill();
  CHECK_FALSE(isSprinting());
  move("Sprinting", 2, 0, { 10, 0, 0 });
  CHECK_FALSE(isSprinting());
  actor.Respawn(false);
  move("Sprinting", 3, 0, { 10, 0, 0 });
  CHECK(isSprinting());

  p.SetUserActor(0, 0);
  CHECK_FALSE(isSprinting());
}

TEST_CASE("BlockActivation", "[Papyrus][ObjectReference][espm]")
{
  PartOne p;
  p.CreateActor(0xff000001, { 0, 0, 0 }, 0, 0x3c);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000001);

  auto& refr = CreateMpObjectReference(p, 0xff000000);

  // Trying to perform activation and fails due to unattached espm
  REQUIRE_THROWS_WITH(refr.Activate(ac),
                      ContainsSubstring("No espm attached"));

  PapyrusObjectReference().BlockActivation(refr.ToVarValue(),
                                           { VarValue(true) });

  refr.events.clear();
  // Nothing happens, but event is fired
  refr.Activate(ac);
  REQUIRE(refr.events.size() == 1);
  REQUIRE(refr.events[0] == "OnActivate");

  PapyrusObjectReference().BlockActivation(refr.ToVarValue(),
                                           { VarValue(false) });
  REQUIRE_THROWS_WITH(refr.Activate(ac),
                      ContainsSubstring("No espm attached"));
}

TEST_CASE("A placed board updates both existing listeners",
          "[Papyrus][ObjectReference]")
{
  PartOne partOne;
  for (unsigned user : { 0u, 1u }) {
    DoConnect(partOne, user);
    partOne.CreateActor(0xff000010 + user, { 10, 20, 30 }, 0, 0x3c);
    partOne.SetUserActor(user, 0xff000010 + user);
  }
  auto& steward = partOne.worldState.GetFormAt<MpActor>(0xff000010);
  auto& neighbor = partOne.worldState.GetFormAt<MpActor>(0xff000011);
  auto board = std::make_unique<MpObjectReference>(
    LocationalData{ { 1, 2, 3 }, {}, FormDesc::Tamriel() },
    partOne.CreateFormCallbacks(), 0x7e8c9, "STAT");
  partOne.worldState.AddForm(std::move(board), 0xff000100);
  auto& refr = partOne.worldState.GetFormAt<MpObjectReference>(0xff000100);
  refr.ForceSubscriptionsUpdate();
  REQUIRE(refr.GetListeners().count(&steward) == 1);
  REQUIRE(refr.GetListeners().count(&neighbor) == 1);
  partOne.Messages().clear();

  PapyrusObjectReference papyrus;
  papyrus.SetAngle(refr.ToVarValue(), { VarValue(0), VarValue(0), VarValue(90) });
  papyrus.MoveTo(refr.ToVarValue(), { steward.ToVarValue(), VarValue(1),
                                    VarValue(2), VarValue(3), VarValue(false) });
  for (unsigned user : { 0u, 1u }) {
    std::vector<nlohmann::json> updates;
    for (const auto& m : partOne.Messages()) {
      if (m.userId != user || m.j.value("idx", 0u) != refr.GetIdx()) {
        continue;
      }
      CHECK(m.j["t"] != MsgType::CreateActor);
      CHECK(m.j["t"] != MsgType::DestroyActor);
      if (m.j["t"] == MsgType::UpdateProperty &&
          m.j["propName"] == "placedTransform") {
        CHECK(m.reliable);
        CHECK(m.j["refrId"] == refr.GetFormId());
        updates.push_back(nlohmann::json::parse(m.j.at("dataDump").get<std::string>()));
      }
    }
    REQUIRE(updates.size() == 2);
    CHECK(updates[0]["pos"] == nlohmann::json::array({ 1, 2, 3 }));
    CHECK(updates[0]["rot"] == nlohmann::json::array({ 0, 0, 90 }));
    CHECK(updates[1]["pos"] == nlohmann::json::array({ 11, 22, 33 }));
    CHECK(updates[1]["rot"] == updates[0]["rot"]);
    CHECK(updates[1]["worldOrCell"] == 0x3c);
  }
}

TEST_CASE("Dynamic ferry deck pose reaches riders and later observers", "[FerryDeck]")
{
  constexpr auto marker = "12345678-1234-1234-1234-123456789abc";
  PartOne server;
  for (unsigned user : { 0u, 1u, 2u }) {
    DoConnect(server, user);
    server.CreateActor(0xff000010 + user, { 100, 200, 30 }, 0, 0x3c);
    if (user != 2) server.SetUserActor(user, 0xff000010 + user);
  }
  auto deck = std::make_unique<MpObjectReference>(
    LocationalData{ { 100, 200, 30 }, {}, FormDesc::Tamriel() },
    server.CreateFormCallbacks(), 0xe87, "STAT");
  deck->PrepareFerryDeck(marker);
  server.worldState.AddForm(std::move(deck), 0xff000100);
  auto& ref = server.worldState.GetFormAt<MpObjectReference>(0xff000100);
  REQUIRE(ref.IsDisabled());
  REQUIRE(server.worldState.FindFerryDeck(ref.GetBaseId(), marker) == ref.GetFormId());
  REQUIRE_THROWS(server.worldState.FindFerryDeck(0xe88, marker));
  REQUIRE_THROWS(ref.MoveFerryDeck(marker, { 110, 210, 30 }, 90));
  REQUIRE_THROWS(ref.SetPropertyValueDump(MpObjectReference::kFerryDeckMarker,
                                         "null", false, false));
  ref.Enable();
  server.Messages().clear();
  REQUIRE_THROWS(ref.MoveFerryDeck("other", { 110, 210, 30 }, 90));
  REQUIRE_THROWS(ref.MoveFerryDeck(marker, { 10000, 0, 0 }, 90));
  REQUIRE_THROWS(ref.MoveFerryDeck(marker, { 110, 210, 30 }, 360));
  REQUIRE(server.Messages().empty());
  ref.MoveFerryDeck(marker, { 110, 210, 30 }, 90);
  for (unsigned user : { 0u, 1u }) {
    size_t updates = 0;
    for (const auto& m : server.Messages()) {
      if (m.userId == user && m.j["t"] == MsgType::UpdateProperty &&
          m.j["propName"] == "placedTransform") {
        ++updates;
        CHECK(m.reliable);
        CHECK(m.j["refrId"] == ref.GetFormId());
        const auto pose = nlohmann::json::parse(m.j.at("dataDump").get<std::string>());
        CHECK(pose["pos"] == nlohmann::json::array({ 110, 210, 30 }));
        CHECK(pose["rot"] == nlohmann::json::array({ 0, 0, 90 }));
        CHECK(pose["worldOrCell"] == 0x3c);
      }
    }
    CHECK(updates == 1);
  }
  server.Messages().clear();
  ref.MoveFerryDeck(marker, { 110, 210, 30 }, 90);
  REQUIRE(server.Messages().empty());
  server.SetUserActor(2, 0xff000012);
  size_t creates = 0;
  for (const auto& m : server.Messages()) {
    if (m.userId == 2 && m.j["t"] == MsgType::CreateActor && m.j["refrId"] == ref.GetFormId()) {
      ++creates;
      CHECK(m.reliable);
      CHECK(m.j["transform"]["pos"] == nlohmann::json::array({ 110, 210, 30 }));
      CHECK(m.j["transform"]["rot"] == nlohmann::json::array({ 0, 0, 90 }));
    }
  }
  CHECK(creates == 1);
}

TEST_CASE("MoveTo", "[Papyrus][ObjectReference]")
{
  PapyrusObjectReference papyrusObjectReference;
  PartOne partOne;
  DoConnect(partOne, 0);
  uint32_t formId =
    partOne.CreateActor(0xff000000, { 666, 666, 666 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  auto& messages = partOne.Messages();
  auto& actor = partOne.worldState.GetFormAt<MpActor>(formId);
  auto& refr = CreateMpObjectReference(partOne, 0xff000001);
  REQUIRE(actor.GetPos() != refr.GetPos());
  papyrusObjectReference.MoveTo(refr.ToVarValue(),
                                { actor.ToVarValue(), VarValue(0), VarValue(0),
                                  VarValue(0), VarValue(true) });
  REQUIRE(refr.GetPos() == actor.GetPos());
  REQUIRE(refr.GetCellOrWorld() == actor.GetCellOrWorld());
  refr.SetPos({ 0, 0, 0 });
  papyrusObjectReference.MoveTo(actor.ToVarValue(),
                                { refr.ToVarValue(), VarValue(0), VarValue(0),
                                  VarValue(0), VarValue(true) });
  REQUIRE(refr.GetPos() == actor.GetPos());
  REQUIRE(refr.GetCellOrWorld() == actor.GetCellOrWorld());
  {
    auto it = std::find_if(
      messages.begin(), messages.end(),
      [](PartOne::Message& msg) { return msg.j["t"] == MsgType::Teleport; });
    REQUIRE(it != messages.end());
  }
}
