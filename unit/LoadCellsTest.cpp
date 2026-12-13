#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <limits>

PartOne& GetPartOne();
extern espm::Loader l;

TEST_CASE("Loading Cells from Solstheim.esm", "[LoadCells]")
{
  auto& p = GetPartOne();
  auto& t = p.worldState.GetNeighborsByPosition(0x04000800, 7, 8);
  REQUIRE(t.size() != 0);
}

TEST_CASE("Check number of messages if player spawned in Skyrim",
          "[LoadCells]")
{
  auto& p = GetPartOne();

  DoConnect(p, 0);
  p.Messages().clear();
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  // Thornswood #6253. The cells around load, and the person is sent their
  // own character; the plugin references nothing has changed are not sent.
  REQUIRE(p.Messages().size() >= 1);
  REQUIRE(p.worldState.GetNeighborsByPosition(0x3c, 0, 0).size() > 1);
  REQUIRE(p.serverState.userInfo[0]->placedAsPluginsNotSent > 0);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("Check number of messages if player spawned in Solstheim",
          "[LoadCells]")
{
  auto& p = GetPartOne();

  DoConnect(p, 0);
  p.Messages().clear();
  p.CreateActor(0xff000000, { 7 * 4096, 8 * 4096, 0 }, 0, 0x04000800);
  p.SetUserActor(0, 0xff000000);

  // Thornswood #6253. Solstheim's doors here are sent; the plugin references
  // nothing has changed are not.
  REQUIRE(p.Messages().size() > 1);
  REQUIRE(p.serverState.userInfo[0]->placedAsPluginsNotSent > 0);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}
