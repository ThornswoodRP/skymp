#pragma once

/*
  THORNSWOOD PATCH (Thornswood #9069, upstream skymp issue 1314): which of
  the game's container changes the scripts are told about.

  The game raises a TESContainerChangedEvent for every item that moves into
  or out of any container or actor in the loaded world, and the platform
  turned each one into a containerChanged event for the scripts: a task
  queued for the next update, four form lookups, a script object, and a call
  into every handler. Upstream measured a level up raising one for almost
  every loaded NPC (the game re-rolls their levelled packs), enough to stutter
  the frame. The same happens whenever the server fills an NPC's or a
  chest's pack (applyInventory does a removeItem or addItem for each entry),
  when an NPC equips or dies, and when a merchant restocks.

  Every handler Thornswood has reads only changes where the person's own
  pack is one side: skymp5-client's containersService, craftService,
  dropItemService and sweetTaffyDynamicPerksService, and the lockpick count
  in Thornswood's front plugin. Each of them threw the rest away after the
  platform had already paid for it. So the platform now hands the scripts
  only a change whose old or new container is the person (the player
  reference, 0x14), and never queues the others.

  What it leaves out is counted and written to the log at most once a
  minute, so a session log shows how many changes the game raised that no
  script was told about.

  No game types here, so misc/tests/person_container_changes_test.cpp runs
  the same decision the platform makes.
*/

#include <cstdint>
#include <string>

namespace PersonContainerChanges {

// The player reference, the same id in every game and every save.
constexpr std::uint32_t kPersonRef = 0x14;

// Whether the scripts are told about a change between these containers.
// 0 is "no container": the world, for a drop or a pickup.
constexpr bool Involves(std::uint32_t oldContainer, std::uint32_t newContainer)
{
  return oldContainer == kPersonRef || newContainer == kPersonRef;
}

// The changes left out since the last line, and when a line is due. Times
// are milliseconds on any steady clock; the platform passes its own.
class LeftOut
{
public:
  static constexpr std::uint64_t kEveryMs = 60000;

  // Counts one change left out. Returns the log line when one is due (the
  // first change left out, and then at most once every kEveryMs), and an
  // empty string otherwise.
  std::string Add(std::uint64_t nowMs)
  {
    ++count;
    ++total;
    if (written && nowMs - lastMs < kEveryMs) {
      return {};
    }
    std::string line = "containerChanged: " + std::to_string(count) +
      " change(s) between other containers not sent to scripts" +
      (written
         ? " in the last " + std::to_string((nowMs - lastMs) / 1000) + " s"
         : "") +
      ", " + std::to_string(total) + " since start";
    written = true;
    lastMs = nowMs;
    count = 0;
    return line;
  }

  std::uint64_t Total() const { return total; }

private:
  bool written = false;
  std::uint64_t lastMs = 0;
  std::uint64_t count = 0;
  std::uint64_t total = 0;
};
}
