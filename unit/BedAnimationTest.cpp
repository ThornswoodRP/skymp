#include "TestUtils.hpp"

TEST_CASE("Bed transitions reach the other player in order", "[PartOne][BedAnimation]")
{
  PartOne server;
  for (uint32_t i = 0; i < 2; ++i) {
    DoConnect(server, i);
    const uint32_t id = 0xff000abc + i;
    server.CreateActor(id, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
    GiveStoredAppearance(server.worldState.GetFormAt<MpActor>(id));
    server.SetUserActor(i, id);
  }
  const auto idx = server.worldState.GetFormAt<MpActor>(0xff000abc).GetIdx();
  uint32_t seq = 0;
  auto relay = [&](const char* name, bool reliable) {
    CAPTURE(name);
    server.Messages().clear();
    const nlohmann::json data = { { "animEventName", name },
                                  { "numChanges", ++seq } };
    DoMessage(server, 0, { { "t", MsgType::UpdateAnimation }, { "idx", idx },
                            { "data", data } });
    size_t received = 0;
    for (const auto& m : server.Messages()) {
      if (m.userId != 1 || m.j.at("t") != MsgType::UpdateAnimation)
        continue;
      ++received;
      CHECK(m.reliable == reliable);
      CHECK(m.j.at("idx") == idx);
      CHECK(m.j.at("data").at("animEventName") == name);
      CHECK(m.j.at("data").at("numChanges") == seq);
    }
    CHECK(received == 1);
  };
  relay("IdleBedLeftEnterStart", true);
  relay("IdleBedExitStart", true);
  relay("IdleWave", false);
  relay("IdleBedRightEnterStart", true);
  relay("IdleBedExitStart", true);
  relay("IdleBedsideWave", false);
  relay("IdleChairLeftExit", false);
}
