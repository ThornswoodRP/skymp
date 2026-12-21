#include "TestUtils.hpp"

#include "MoveInterest.h"
#include <cmath>
#include <limits>

// Thornswood #9058: interest management, upstream SkyMP pull request 2794
// changed for moves sent on change (#6247). See MoveInterest.h.

TEST_CASE("A recipient's share of moves steps down with distance",
          "[MoveInterest]")
{
  const float full = MoveInterest::kFullRateUnits;
  auto sqr = [](float d) { return d * d; };

  REQUIRE(MoveInterest::SkipFactor(0.f, false) == 1);
  REQUIRE(MoveInterest::SkipFactor(sqr(full), false) == 1);
  REQUIRE(MoveInterest::SkipFactor(sqr(full + 1.f), false) == 2);
  REQUIRE(MoveInterest::SkipFactor(sqr(full * 2.f), false) == 2);
  REQUIRE(MoveInterest::SkipFactor(sqr(full * 2.f + 1.f), false) == 3);
  REQUIRE(MoveInterest::SkipFactor(sqr(full * 4.f), false) == 3);
  REQUIRE(MoveInterest::SkipFactor(sqr(full * 4.f + 1.f), false) == 4);
  REQUIRE(MoveInterest::SkipFactor(1e12f, false) == MoveInterest::kMaxSkip);

  // A drawn weapon on either side: a bow or a spell reaches further than
  // the full-rate radius.
  REQUIRE(MoveInterest::SkipFactor(1e12f, true) == 1);

  // A distance that is not a number is never thinned.
  REQUIRE(MoveInterest::SkipFactor(std::numeric_limits<float>::quiet_NaN(),
                                   false) == 1);
}

TEST_CASE("Every pair is sent exactly one move in each window, whatever the "
          "pace",
          "[MoveInterest]")
{
  for (uint32_t skip = 1; skip <= MoveInterest::kMaxSkip; ++skip) {
    for (uint32_t sender : { 0x14u, 0xff000abcu, 0xff123456u, 0x0010f00du }) {
      for (Networking::UserId user = 0; user < 40; ++user) {
        // Any `skip` consecutive move numbers hold exactly one that goes.
        for (uint32_t start = 1; start < 50; ++start) {
          int sent = 0;
          for (uint32_t seq = start; seq < start + skip; ++seq) {
            sent += MoveInterest::Transmits(skip, sender, user, seq) ? 1 : 0;
          }
          REQUIRE(sent == 1);
        }
      }
    }
  }
}

TEST_CASE("One mover's distant recipients are spread over the window",
          "[MoveInterest]")
{
  // With 200 recipients two bands out, each of the four numbers in the
  // window carries some of them: they are not all sent the same move.
  const uint32_t skip = 4;
  int perPhase[skip] = {};
  for (Networking::UserId user = 0; user < 200; ++user) {
    for (uint32_t seq = 0; seq < skip; ++seq) {
      if (MoveInterest::Transmits(skip, 0xff000abc, user, seq)) {
        ++perPhase[seq];
      }
    }
  }
  for (uint32_t i = 0; i < skip; ++i) {
    REQUIRE(perPhase[i] > 20);
  }
}

TEST_CASE("A far person is sent a share of the moves, a near one all, and "
          "the settled move reaches both",
          "[MoveInterest][PartOne]")
{
  PartOne partOne;

  // The mover.
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, -1.f, 1.f }, 180.f, 0x3c);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xff000ABC));
  partOne.SetUserActor(0, 0xff000ABC);

  // Beside the mover.
  DoConnect(partOne, 1);
  partOne.CreateActor(0xff00ABCD, { 100.f, -1.f, 1.f }, 180.f, 0x3c);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xff00ABCD));
  partOne.SetUserActor(1, 0xff00ABCD);

  // In the next chunk, 5000 units away: between twice the full-rate radius
  // (4096) and four times it (8192), so one in three of the mover's moves.
  DoConnect(partOne, 2);
  partOne.CreateActor(0xff00BBBB, { 5001.f, -1.f, 1.f }, 180.f, 0x3c);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xff00BBBB));
  partOne.SetUserActor(2, 0xff00BBBB);

  auto& distant = partOne.worldState.GetFormAt<MpActor>(0xff00BBBB);
  REQUIRE(std::find(distant.GetActorListeners().begin(),
                    distant.GetActorListeners().end(),
                    &partOne.worldState.GetFormAt<MpActor>(0xff000ABC)) !=
          distant.GetActorListeners().end());
  REQUIRE(MoveInterest::SkipFactor(5000.f * 5000.f, false) == 3);

  uint32_t clientSeq = 0;
  auto move = [&](bool settled, bool weaponDrawn) {
    auto j = jMovement;
    j["data"]["moveSeq"] = ++clientSeq;
    j["data"]["isWeapDrawn"] = weaponDrawn;
    if (settled) {
      j["data"]["settled"] = true;
    }
    partOne.Messages().clear();
    DoMessage(partOne, 0, j);
    std::vector<Networking::UserId> to;
    for (auto& m : partOne.Messages()) {
      if (m.j["t"] == MsgType::UpdateMovement) {
        to.push_back(m.userId);
      }
    }
    return to;
  };
  auto has = [](const std::vector<Networking::UserId>& to,
                Networking::UserId user) {
    return std::find(to.begin(), to.end(), user) != to.end();
  };

  int nearSent = 0;
  int farSent = 0;
  for (int i = 0; i < 12; ++i) {
    auto to = move(false, false);
    REQUIRE_FALSE(has(to, 0)); // never back to the sender (#6251)
    nearSent += has(to, 1) ? 1 : 0;
    farSent += has(to, 2) ? 1 : 0;
  }
  REQUIRE(nearSent == 12);
  REQUIRE(farSent == 4);

  // The move sent once nothing changes any more goes to everybody.
  auto settled = move(true, false);
  REQUIRE(has(settled, 1));
  REQUIRE(has(settled, 2));

  // With a weapon drawn every move goes to everybody, at any distance.
  for (int i = 0; i < 6; ++i) {
    auto to = move(false, true);
    REQUIRE(has(to, 1));
    REQUIRE(has(to, 2));
  }
}
