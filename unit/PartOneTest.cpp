#include "GameClockMessage.h"
#include "MsgType.h"
#include "TestUtils.hpp"
#include <chrono>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <sstream>

using Catch::Matchers::ContainsSubstring;

TEST_CASE("PartOne API doesn't crash when bad userId passed", "[PartOne]")
{
  PartOne partOne;

  REQUIRE_THROWS_WITH(partOne.GetUserActor(Networking::InvalidUserId),
                      ContainsSubstring("User with id 65535 doesn't exist"));

  REQUIRE_THROWS_WITH(partOne.SetUserActor(Networking::InvalidUserId, 0),
                      ContainsSubstring("User with id 65535 doesn't exist"));
}

TEST_CASE("SetUserActor doesn't accept disabled actors", "[PartOne]")
{

  PartOne partOne;
  partOne.CreateActor(0xff000000, { 0, 0, 0 }, 0.0, 0x3c);
  partOne.SetEnabled(0xff000000, false);

  DoConnect(partOne, 0);

  REQUIRE_THROWS_WITH(partOne.SetUserActor(0, 0xff000000),
                      ContainsSubstring("Actor with id ff000000 is disabled"));
}

TEST_CASE("OnConnect/OnDisconnect", "[PartOne]")
{
  auto lst = FakeListener::New();
  PartOne partOne(lst);

  DoConnect(partOne, 0);
  DoDisconnect(partOne, 0);

  REQUIRE_THAT(lst->str(), ContainsSubstring("OnConnect(0)\nOnDisconnect(0)"));
}

TEST_CASE("OnCustomPacket", "[PartOne]")
{
  auto lst = FakeListener::New();
  PartOne partOne(lst);

  DoConnect(partOne, 0);
  DoMessage(partOne, 0,
            nlohmann::json{
              { "t", MsgType::CustomPacket },
              { "contentJsonDump", nlohmann::json{ { "x", "y" } }.dump() } });
  REQUIRE_THAT(lst->str(),
               ContainsSubstring("OnCustomPacket(0, {\"x\":\"y\"})"));
}

TEST_CASE("Messages for non-existent users", "[PartOne]")
{
  struct LoggerGuard
  {
    std::shared_ptr<spdlog::logger> old;
    LoggerGuard() { old = spdlog::default_logger(); }
    ~LoggerGuard() { spdlog::set_default_logger(old); }
  } guard;

  std::ostringstream oss;
  auto oss_sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(oss);
  auto logger = std::make_shared<spdlog::logger>("test", oss_sink);
  logger->set_pattern("%v");
  logger->set_level(spdlog::level::err);
  spdlog::set_default_logger(logger);

  PartOne partOne;

  DoMessage(partOne, 0,
            nlohmann::json{
              { "t", MsgType::CustomPacket },
              { "contentJsonDump", nlohmann::json{ { "x", "y" } }.dump() } });

  REQUIRE_THAT(
    oss.str(),
    ContainsSubstring("PartOne::HandleMessagePacket - received "
                      "Message packet from non-existing user 0, ignoring"));

  // Check valid case
  oss.str("");
  oss.clear();

  DoConnect(partOne, 0);

  DoMessage(partOne, 0,
            nlohmann::json{
              { "t", MsgType::CustomPacket },
              { "contentJsonDump", nlohmann::json{ { "x", "y" } }.dump() } });

  REQUIRE(oss.str().empty());

  DoDisconnect(partOne, 0);

  DoMessage(partOne, 0,
            nlohmann::json{
              { "t", MsgType::CustomPacket },
              { "contentJsonDump", nlohmann::json{ { "x", "y" } }.dump() } });

  REQUIRE_THAT(
    oss.str(),
    ContainsSubstring("PartOne::HandleMessagePacket - received "
                      "Message packet from non-existing user 0, ignoring"));
}

TEST_CASE("Disconnect event sent before user actually disconnects",
          "[PartOne]")
{
  static auto partOne = std::make_shared<PartOne>();

  using Base = FakeListener;
  class MyFakeListener : public Base
  {
  public:
    void OnDisconnect(Networking::UserId userId) override
    {
      REQUIRE(partOne->IsConnected(userId));
      Base::OnDisconnect(userId);
    }
  };
  auto lst = std::make_shared<MyFakeListener>();
  partOne->AddListener(lst);

  REQUIRE(!partOne->IsConnected(0));
  DoConnect(*partOne, 0);
  REQUIRE(partOne->IsConnected(0));
  DoDisconnect(*partOne, 0);
  REQUIRE(!partOne->IsConnected(0));

  REQUIRE_THAT(lst->str(), ContainsSubstring("OnConnect(0)\nOnDisconnect(0)"));
  partOne.reset();
}

TEST_CASE("Server custom packet", "[PartOne]")
{

  PartOne partOne;

  DoConnect(partOne, 1);
  partOne.Messages().clear(); // the game clock sent on connect (#9083)

  partOne.SendCustomPacket(1, nlohmann::json({ { "x", "y" } }).dump());
  REQUIRE(partOne.Messages().size() == 1);
  REQUIRE(partOne.Messages()[0].j.dump() ==
          nlohmann::json{
            { "t", static_cast<int>(MsgType::CustomPacket) },
            { "contentJsonDump", nlohmann::json{ { "x", "y" } }.dump() } }
            .dump());
  REQUIRE(partOne.Messages()[0].userId == 1);
  REQUIRE(partOne.Messages()[0].reliable);
}

TEST_CASE("Connecting sends the server's clock before anything else",
          "[PartOne]")
{
  // Thornswood #9083: each game takes its hour from this clock, not from
  // its own PC clock.
  PartOne partOne;
  auto nowMs = [] {
    return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count());
  };

  const auto before = nowMs();
  DoConnect(partOne, 4);
  const auto after = nowMs();

  REQUIRE(partOne.Messages().size() == 1);
  const auto& sent = partOne.Messages()[0];
  REQUIRE(sent.userId == 4);
  REQUIRE(sent.reliable);
  REQUIRE(sent.j.at("t") == static_cast<int>(MsgType::GameClock));
  auto* clock = dynamic_cast<GameClockMessage*>(sent.message.get());
  REQUIRE(clock);
  REQUIRE(clock->unixMs >= before);
  REQUIRE(clock->unixMs <= after);

  DoDisconnect(partOne, 4);
}

TEST_CASE("Realm clock settings reach connected and new games",
          "[PartOne][GameClock]")
{
  PartOne server, other;
  DoConnect(server, 0);
  DoConnect(server, 1);
  DoConnect(other, 0);
  server.Messages().clear();
  other.Messages().clear();
  const auto real = GameClock::RealmClock::RealNowMs();
  const auto game = real + 3600000;
  server.SetRealmClock({real, game, 20});
  REQUIRE(server.Messages().size() == 2);
  for (const auto& sent : server.Messages()) {
    REQUIRE(sent.reliable);
    const auto* clock = dynamic_cast<GameClockMessage*>(sent.message.get());
    REQUIRE(clock);
    REQUIRE(clock->unixMs >= game);
    REQUIRE(clock->rate == 20);
  }
  REQUIRE(other.Messages().empty());
  REQUIRE(other.worldState.gameClock.Get().rate == 1);
  REQUIRE(server.worldState.gameClock.AtRealMs(real + 1000) == game + 20000);
  server.Messages().clear();
  DoConnect(server, 2);
  REQUIRE(server.Messages().size() == 1);
  REQUIRE(server.Messages()[0].j.at("rate") == 20);
  REQUIRE_THROWS(server.SetRealmClock({real, game, 0}));
  REQUIRE(server.worldState.gameClock.Get().rate == 20);
}
