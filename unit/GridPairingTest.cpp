#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

extern espm::Loader& GetEspmLoader();

// Thornswood #9055, after upstream SkyMP pull request 2508. No reference
// keeps a set of its listeners or emitters any more: whom it hears and who
// hears it are worked out from the grid, and only an actor listener is kept
// (GetActorListeners). These hold the pairings the sets used to hold.

namespace grid_pairing_test {

MpObjectReference& PlaceBox(PartOne& p, uint32_t id, const NiPoint3& pos)
{
  auto refr = std::make_unique<MpObjectReference>(
    LocationalData{ pos, {}, FormDesc::Tamriel() }, p.CreateFormCallbacks(), 0,
    "CONT");
  p.worldState.AddForm(std::move(refr), id);
  auto& ref = p.worldState.GetFormAt<MpObjectReference>(id);
  ref.ForceSubscriptionsUpdate();
  return ref;
}

MpActor& PlacePerson(PartOne& p, Networking::UserId userId, uint32_t id,
                     const NiPoint3& pos, bool withFace)
{
  p.CreateActor(id, pos, 0, 0x3c);
  DoConnect(p, userId);
  p.SetUserActor(userId, id);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  if (withFace) {
    GiveStoredAppearance(actor);
  }
  return actor;
}

MpActor& PlaceNpc(PartOne& p, uint32_t id, const NiPoint3& pos)
{
  auto npc =
    std::make_unique<MpActor>(LocationalData{ pos, {}, FormDesc::Tamriel() },
                              p.CreateFormCallbacks(), 0x1e7a4);
  p.worldState.AddForm(std::move(npc), id);
  auto& actor = p.worldState.GetFormAt<MpActor>(id);
  actor.ForceSubscriptionsUpdate();
  return actor;
}

bool Hears(const MpActor& listener, const MpObjectReference& emitter)
{
  const auto& listeners = emitter.GetActorListeners();
  return std::find(listeners.begin(), listeners.end(), &listener) !=
    listeners.end();
}

// Two grid cells and more apart: not in the 3 by 3 cells around each other.
constexpr float kFar = 4096.f * 5;

}

using namespace grid_pairing_test;

TEST_CASE("A person who walks away leaves the objects behind, and pairs "
          "with the ones they reach",
          "[GridPairing]")
{
  PartOne p;
  auto& behind = PlaceBox(p, 0xff00a001, { 100, 100, 0 });
  auto& ahead = PlaceBox(p, 0xff00a002, { kFar + 100, 100, 0 });
  auto& person = PlacePerson(p, 0, 0xff00a100, { 0, 0, 0 }, true);

  REQUIRE(Hears(person, behind));
  REQUIRE_FALSE(Hears(person, ahead));
  REQUIRE(person.GetEmitters().count(&behind) == 1);
  REQUIRE(person.GetListeners().count(&behind) == 1);
  REQUIRE(behind.GetListeners() == std::set<MpObjectReference*>{ &person });

  person.SetPos({ kFar, 0, 0 });
  REQUIRE_FALSE(Hears(person, behind));
  REQUIRE(Hears(person, ahead));
  REQUIRE(person.GetEmitters().count(&behind) == 0);
  REQUIRE(person.GetListeners().count(&behind) == 0);
  REQUIRE(behind.GetListeners().empty());

  person.SetPos({ 0, 0, 0 });
  REQUIRE(Hears(person, behind));
  REQUIRE_FALSE(Hears(person, ahead));
}

TEST_CASE("Somebody with no face who walks away is no longer sent the "
          "people they left",
          "[GridPairing]")
{
  PartOne p;
  auto& shown = PlacePerson(p, 0, 0xff00a100, { 0, 0, 0 }, true);
  auto& faceless = PlacePerson(p, 1, 0xff00a101, { 100, 0, 0 }, false);

  // Nobody is shown a person with no face; they are shown everybody.
  REQUIRE(Hears(faceless, shown));
  REQUIRE_FALSE(Hears(shown, faceless));

  // The kept listener sets let the face-shown person go on sending to
  // the faceless one after they left: only the leaver's own set was
  // compared, and it never held the person it was hidden from.
  faceless.SetPos({ kFar, 0, 0 });
  REQUIRE_FALSE(Hears(faceless, shown));
  REQUIRE(shown.GetEmitters().count(&faceless) == 0);

  faceless.SetPos({ 100, 0, 0 });
  REQUIRE(Hears(faceless, shown));

  // A face stored where they stand shows them at once.
  GiveStoredAppearance(faceless);
  REQUIRE(Hears(shown, faceless));
}

TEST_CASE("A person who goes to another world is unpaired from everything "
          "in the old one",
          "[GridPairing]")
{
  PartOne p;
  auto& box = PlaceBox(p, 0xff00a001, { 100, 100, 0 });
  auto& other = PlacePerson(p, 1, 0xff00a101, { 200, 0, 0 }, true);
  auto& person = PlacePerson(p, 0, 0xff00a100, { 0, 0, 0 }, true);
  REQUIRE(Hears(person, box));
  REQUIRE(Hears(person, other));
  REQUIRE(Hears(other, person));

  // A world the server made, from no plugin.
  person.SetCellOrWorld(FormDesc(0x1234, ""));
  REQUIRE_FALSE(Hears(person, box));
  REQUIRE_FALSE(Hears(person, other));
  REQUIRE_FALSE(Hears(other, person));
  REQUIRE(Hears(person, person));

  person.SetCellOrWorld(FormDesc::Tamriel());
  REQUIRE(Hears(person, box));
  REQUIRE(Hears(person, other));
  REQUIRE(Hears(other, person));
}

TEST_CASE("A disabled person is not heard, and still hears what is around "
          "until they are gone",
          "[GridPairing]")
{
  PartOne p;
  auto& box = PlaceBox(p, 0xff00a001, { 100, 100, 0 });
  auto& other = PlacePerson(p, 1, 0xff00a101, { 200, 0, 0 }, true);
  auto& person = PlacePerson(p, 0, 0xff00a100, { 0, 0, 0 }, true);

  person.Disable();
  REQUIRE_FALSE(Hears(other, person));
  REQUIRE(person.GetListeners().empty());
  REQUIRE(Hears(person, box));
  REQUIRE(Hears(person, other));
  REQUIRE(person.GetEmitters() ==
          std::set<MpObjectReference*>{ &box, &other });

  // The other walks away from where the disabled one stands.
  other.SetPos({ kFar, 0, 0 });
  REQUIRE_FALSE(Hears(person, other));

  person.Enable();
  REQUIRE(Hears(person, box));
  REQUIRE_FALSE(Hears(person, other));
  REQUIRE(person.GetListeners().count(&box) == 1);
}

TEST_CASE("Two server NPCs are not paired, and are as soon as one is given "
          "back",
          "[GridPairing][espm]")
{
  PartOne p;
  p.AttachEspm(&GetEspmLoader());
  auto& first = PlaceNpc(p, 0xff00a201, { 1, 1, 1 });
  auto& second = PlaceNpc(p, 0xff00a202, { 50, 1, 1 });
  REQUIRE(Hears(first, second));
  REQUIRE(Hears(second, first));

  first.SetServerControlled(true);
  second.SetServerControlled(true);
  REQUIRE_FALSE(Hears(first, second));
  REQUIRE_FALSE(Hears(second, first));
  REQUIRE(Hears(first, first));

  // Neither moved: giving control back pairs it at once.
  second.SetServerControlled(false);
  REQUIRE(Hears(first, second));
  REQUIRE(Hears(second, first));

  second.SetServerControlled(true);
  REQUIRE_FALSE(Hears(first, second));
  REQUIRE_FALSE(Hears(second, first));
}
