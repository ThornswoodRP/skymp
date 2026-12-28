// Thornswood #4618. The reader's game does nothing for a spell tome: it asks.
// An accepted read sends that game the spell and a pack one tome lighter, once
// however often it asks. A refused one leaves the tome and sends no pack.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActionListener.h"
#include "OnEquipMessage.h"
#include <algorithm>
#include <string>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kTomeReader = 0xff000a46;
constexpr uint32_t kTomeOfFlames = 0x9cd51;
constexpr uint32_t kSpellOfFlames = 0x12fcd;

class TomeRuling : public FakeListener
{
public:
  explicit TomeRuling(bool allowed_)
    : allowed(allowed_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    return allowed || std::string(event.GetName()) != "onReadBook";
  }

private:
  bool allowed;
};

struct TomeReading
{
  explicit TomeReading(bool allowed)
    : p(GetPartOne())
    , ruling(std::make_shared<TomeRuling>(allowed))
  {
    p.AddListener(ruling);
    DoConnect(p, 0);
    p.CreateActor(kTomeReader, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, kTomeReader);
    Reader().AddItem(kTomeOfFlames, 2);
    p.Tick();
    p.Messages().clear();
  }

  ~TomeReading()
  {
    p.DestroyActor(kTomeReader);
    DoDisconnect(p, 0);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), ruling), ls.end());
  }

  MpActor& Reader() { return p.worldState.GetFormAt<MpActor>(kTomeReader); }

  void Read()
  {
    RawMessageData rawMsgData;
    rawMsgData.userId = 0;
    OnEquipMessage msg;
    msg.baseId = kTomeOfFlames;
    p.GetActionListener().OnEquip(rawMsgData, msg);
    p.Tick(); // the pack and the snippets go out with the tick
  }

  size_t SpellsSent(const char* function)
  {
    size_t n = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
          m.j["class"] == "Actor" && m.j["function"] == function) {
        REQUIRE(m.reliable);
        REQUIRE(m.j["selfId"] == 0x14);
        REQUIRE(m.j["arguments"][0]["formId"] == kSpellOfFlames);
        ++n;
      }
    }
    return n;
  }

  size_t PacksSent()
  {
    return std::count_if(
      p.Messages().begin(), p.Messages().end(), [](const auto& m) {
        return m.userId == 0 && m.j["t"] == MsgType::SetInventory;
      });
  }

  PartOne& p;
  std::shared_ptr<TomeRuling> ruling;
};
}

TEST_CASE("An accepted tome sends its reader the spell and spends one tome",
          "[Thornswood4618][espm]")
{
  TomeReading reading(true);
  reading.Read();
  REQUIRE(reading.Reader().IsSpellLearned(kSpellOfFlames));
  REQUIRE(reading.Reader().GetInventory().GetItemCount(kTomeOfFlames) == 1);
  REQUIRE(reading.SpellsSent("AddSpell") == 1);
  REQUIRE(reading.PacksSent() == 1);

  // Asked again before the answer reached the reader: nothing more happens.
  reading.p.Messages().clear();
  reading.Read();
  REQUIRE(reading.Reader().GetInventory().GetItemCount(kTomeOfFlames) == 1);
  REQUIRE(reading.SpellsSent("AddSpell") == 0);
  REQUIRE(reading.PacksSent() == 0);
}

TEST_CASE("A refused tome stays, with no spell and no pack sent",
          "[Thornswood4618][espm]")
{
  TomeReading reading(false);
  reading.Read();
  REQUIRE_FALSE(reading.Reader().IsSpellLearned(kSpellOfFlames));
  REQUIRE(reading.Reader().GetInventory().GetItemCount(kTomeOfFlames) == 2);
  REQUIRE(reading.SpellsSent("AddSpell") == 0);
  REQUIRE(reading.PacksSent() == 0);
}
