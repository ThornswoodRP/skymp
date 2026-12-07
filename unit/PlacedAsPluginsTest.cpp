#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "Messages.h"

// Thornswood #6253. Upstream sent a CreateActor for every reference the
// server holds near a person, changed or not: 316 at Whiterun's gate and up
// to 655 in Solitude, read from the five masters. A client's own plugins
// already place an unchanged one exactly so, and the client now blocks
// presses on the placed references the server holds as each cell loads
// (ObjectReferenceEx.dealWithPlacedRefs), so the server sends only what
// differs: references something has changed, doors (the client makes a view
// of each), and actors.

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

namespace {
constexpr uint32_t kWhiterun = 0x1a26f;
constexpr uint32_t kBarrel = 0x20570; // BarrelFood01, Whiterun market
const NiPoint3 kAtBarrel = { 21272.f, -7816.f, -3608.f };
// The town side of Whiterun's gate: where the door from Tamriel puts a person.
const NiPoint3 kAtGate = { 19516.f, -7428.f, -3640.f };
constexpr uint32_t kGateDoor = 0x1b1f3;

std::vector<nlohmann::json> MessagesTo(PartOne& partOne,
                                       Networking::UserId userId, MsgType type)
{
  std::vector<nlohmann::json> out;
  for (auto& m : partOne.Messages()) {
    if (m.userId == userId && m.j.value("t", -1) == static_cast<int>(type)) {
      out.push_back(m.j);
    }
  }
  return out;
}

size_t CreatesOf(PartOne& partOne, Networking::UserId userId, uint32_t refrId)
{
  size_t n = 0;
  for (auto& j : MessagesTo(partOne, userId, MsgType::CreateActor)) {
    if (j.contains("refrId") && j["refrId"].get<uint64_t>() == refrId) {
      ++n;
    }
  }
  return n;
}
}

TEST_CASE("A plugin reference nothing has changed is not sent; a changed one "
          "is",
          "[PartOne][espm][PlacedAsPlugins]")
{
  auto& partOne = GetPartOne();
  partOne.Messages().clear();

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, kAtBarrel, 0, kWhiterun);
  partOne.SetUserActor(0, 0xff000000);

  auto& barrel = partOne.worldState.GetFormAt<MpObjectReference>(kBarrel);
  REQUIRE(barrel.IsAsThePluginsPlaceIt());
  REQUIRE(CreatesOf(partOne, 0, kBarrel) == 0);
  REQUIRE(partOne.serverState.userInfo[0]->placedAsPluginsNotSent > 0);
  REQUIRE(partOne.serverState.userInfo[0]->createsSent >= 1); // their own

  SECTION("A change made while the person is near still reaches them")
  {
    partOne.Messages().clear();
    barrel.SetOpen(true);
    auto updates = MessagesTo(partOne, 0, MsgType::UpdateProperty);
    REQUIRE(updates.size() == 1);
    REQUIRE(updates[0]["idx"] == barrel.GetIdx());
    REQUIRE(updates[0]["propName"] == "isOpen");
    REQUIRE(updates[0]["dataDump"] == "true");
    REQUIRE(!barrel.IsAsThePluginsPlaceIt());

    SECTION("and somebody arriving later is sent it")
    {
      DoConnect(partOne, 1);
      partOne.CreateActor(0xff000001, kAtBarrel, 0, kWhiterun);
      partOne.SetUserActor(1, 0xff000001);
      REQUIRE(CreatesOf(partOne, 1, kBarrel) == 1);
      DoDisconnect(partOne, 1);
      partOne.DestroyActor(0xff000001);
    }
  }

  SECTION("A reference changed and changed back is still sent: a client "
          "that saw the change keeps it until told")
  {
    barrel.SetOpen(true);
    barrel.SetOpen(false);
    DoConnect(partOne, 1);
    partOne.CreateActor(0xff000001, kAtBarrel, 0, kWhiterun);
    partOne.SetUserActor(1, 0xff000001);
    REQUIRE(CreatesOf(partOne, 1, kBarrel) == 1);
    DoDisconnect(partOne, 1);
    partOne.DestroyActor(0xff000001);
  }

  SECTION("Leaving sends no DestroyActor for a reference the client keeps "
          "no view of")
  {
    partOne.Messages().clear();
    partOne.worldState.GetFormAt<MpActor>(0xff000000).SetPos({ 0, 0, 0 });
    for (auto& j : MessagesTo(partOne, 0, MsgType::DestroyActor)) {
      REQUIRE(j["idx"] != barrel.GetIdx());
    }
  }

  DoDisconnect(partOne, 0);
  partOne.DestroyActor(0xff000000);
}

TEST_CASE("A reference loaded with a saved change form is sent",
          "[PartOne][espm][PlacedAsPlugins]")
{
  MpChangeForm saved;
  {
    auto& first = GetPartOne();
    auto& barrel = first.worldState.GetFormAt<MpObjectReference>(kBarrel);
    barrel.SetOpen(true);
    barrel.SetOpen(false);
    saved = barrel.GetChangeForm();
  }

  PartOne restarted;
  restarted.AttachEspm(&GetEspmLoader());
  restarted.worldState.LoadChangeForm(saved, restarted.CreateFormCallbacks());
  DoConnect(restarted, 0);
  restarted.CreateActor(0xff000000, kAtBarrel, 0, kWhiterun);
  restarted.SetUserActor(0, 0xff000000);

  auto& barrel = restarted.worldState.GetFormAt<MpObjectReference>(kBarrel);
  REQUIRE(!barrel.IsAsThePluginsPlaceIt());
  REQUIRE(CreatesOf(restarted, 0, kBarrel) == 1);

  DoDisconnect(restarted, 0);
  restarted.DestroyActor(0xff000000);
}

TEST_CASE("Entering Whiterun at the gate: only doors and the person's own "
          "character are sent",
          "[PartOne][espm][PlacedAsPlugins]")
{
  auto& partOne = GetPartOne();
  partOne.Messages().clear();

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, kAtGate, 0, kWhiterun);
  partOne.SetUserActor(0, 0xff000000);

  size_t held = 0, doors = 0, unchanged = 0;
  const int16_t cellX = static_cast<int16_t>(kAtGate.x / 4096);
  const int16_t cellY = static_cast<int16_t>(kAtGate.y / 4096);
  for (auto ref :
       partOne.worldState.GetNeighborsByPosition(kWhiterun, cellX, cellY)) {
    // A reference with a primitive (a trigger box) never had a message.
    if (ref->AsActor() || !ref->IsEspmForm() || ref->HasPrimitive()) {
      continue;
    }
    ++held;
    if (ref->GetBaseType() == "DOOR") {
      ++doors;
      REQUIRE(CreatesOf(partOne, 0, ref->GetFormId()) == 1);
    } else if (ref->IsAsThePluginsPlaceIt()) {
      ++unchanged;
      REQUIRE(CreatesOf(partOne, 0, ref->GetFormId()) == 0);
    }
  }
  REQUIRE(CreatesOf(partOne, 0, kGateDoor) == 1);

  const auto& info = *partOne.serverState.userInfo[0];
  const auto creates = MessagesTo(partOne, 0, MsgType::CreateActor).size();
  WARN("Whiterun gate (#6253): "
       << held << " plugin references held near, " << doors
       << " of them doors; " << unchanged << " unchanged and not sent; "
       << creates << " CreateActor sent (" << info.createsSent << " counted), "
       << info.placedAsPluginsNotSent << " counted not sent");
  REQUIRE(held > 200);
  REQUIRE(unchanged > 0);
  REQUIRE(info.placedAsPluginsNotSent == unchanged);
  REQUIRE(info.createsSent == creates);
  REQUIRE(creates <= held - unchanged + 1);

  DoDisconnect(partOne, 0);
  partOne.DestroyActor(0xff000000);
}
