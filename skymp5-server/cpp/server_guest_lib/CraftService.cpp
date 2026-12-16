#include "CraftService.h"

#include "ProfessionCraftingGates.h"

#include "ConditionsEvaluator.h"
#include "MpActor.h"
#include "PartOne.h"
#include "RawMessageData.h"
#include "WorldState.h"
#include "archives/JsonOutputArchive.h"
#include "gamemode_events/CraftEvent.h"
#include "gamemode_events/CraftWorkEvent.h"
#include "libespm/Convert.h"
#include "libespm/ARMO.h"
#include "libespm/ENCH.h"
#include "libespm/INGR.h"
#include "libespm/WEAP.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <spdlog/spdlog.h>
#include <vector>

namespace {
/*
  THORNSWOOD PATCH (Thornswood #1618). The inputs are checked against the
  actor's own inventory before the gamemode is asked.

  The recipe is matched against what the client says went in, and
  CraftEvent::OnFireSuccess removes the inputs only after mp.onCraft has run.
  When the server did not hold them, that removal threw ("Source inventory
  doesn't have enough") after the gamemode had already acted on the craft:
  taken the charcoal and the tool handle, started the key timer, credited the
  work. So a craft whose inputs the server does not hold is refused here,
  before CraftEvent exists, and the gamemode never hears of it. Counts are
  summed per base id, so a recipe that lists one item twice needs both.
  THORNSWOOD PATCH (Thornswood #3159). And where each input comes from: the
  pack first, then the containers of the stock open at this bench
  (MpActor::BenchStock), in the order the gamemode named them. The answer is
  the part the containers give, empty when the pack gives it all, and
  nullopt when the pack and the stock together fall short, which refuses the
  craft as before. OnFireSuccess takes each part from where this says.

  What counts is what a removal can take: an entry that carries nothing but
  a base and a count, because the inputs the client names carry nothing else.
  This used to count every entry of the base (Inventory::GetItemCount), so a
  pack holding only a worn one passed here and threw at the removal, after
  the gamemode had acted, which is the case #1618 closed for a missing input.

  THORNSWOOD PATCH (Thornswood #3163). And a stack that differs from the
  plain item only in its name, which a removal takes too
  (Inventory::ResolveRemoval). Food carries its days left on its name, so
  raw meat that has sat a day is "Venison (6 days left)" in a pack and in a
  chest alike, and the client names an input by its base id alone. The plain
  stacks go first everywhere, the pack's and then each container's, and only
  then the named ones in the same order, so a craft the plain stacks cover
  takes exactly what it took before. A stack that differs in anything but its
  name (worn, tempered, enchanted) is still never an input. Each draw is the
  stacks it takes from its container, each with its own name, so onCraft is
  told which named stack an input comes off (CraftEvent's seventh and eighth
  arguments) and OnFireSuccess takes exactly those.
*/
/*
  THORNSWOOD PATCH (Thornswood #4608). AN INPUT THE CLIENT NAMES BY ITS STACK.

  A piece put on an arcane enchanter is one stack of the pack, and a worn,
  crude or masterwork piece is a stack of its own, told apart by its name
  ("Iron Sword (85%)", durability.md in Thornswood). The client used to name
  every input by its record alone, so with a plain sword and a worn one in
  the pack the plain one was taken whichever went on the enchanter. Now the
  client names the stack that left its pack there (craftService.ts), and an
  input carrying a name is that stack and nothing else: it is counted here
  off that stack alone, taken off it alone (Inventory::ResolveRemoval), and
  only from the pack, since the game's menu lists the pack and never the
  bench's stock. What it takes is held back from the named stacks a plain
  input of the same record may fall back on, so the two never count the same
  piece. A craft whose named stack the pack does not hold is refused, as any
  craft is whose inputs the server does not hold.

  The other extra of an input is never the client's to say (WhatClientMaySay
  in OnCraftItem): an input is its record, its count and, when it names one,
  its stack's name.
*/
uint64_t StackCount(const Inventory& inventory, const Inventory::Entry& stack)
{
  // Thornswood #9080: a named stack counts its stolen units too, as
  // Inventory::ResolveRemoval takes them.
  Inventory::Entry wanted = stack;
  wanted.owner.reset();
  uint64_t sum = 0;
  for (const auto& entry : inventory.entries) {
    Inventory::Entry held = entry;
    held.owner.reset();
    if (held.EqualExceptCount(wanted)) {
      sum += entry.count;
    }
  }
  return sum;
}

uint64_t TakeableCount(const Inventory& inventory, uint32_t baseId, bool named)
{
  const Inventory::Entry plain(baseId, 1);
  uint64_t sum = 0;
  for (const auto& entry : inventory.entries) {
    if (named != entry.name.has_value()) {
      continue;
    }
    Inventory::Entry unnamed = entry;
    unnamed.name.reset();
    // Thornswood #9080: stolen goods are crafted with as the holder's own
    // (Inventory::ResolveRemoval takes them after the rest).
    unnamed.owner.reset();
    if (unnamed.EqualExceptCount(plain)) {
      sum += entry.count;
    }
  }
  return sum;
}

std::optional<std::vector<CraftEvent::StockDraw>> PlanInputs(
  MpActor& me, const std::vector<Inventory::Entry>& entries,
  uint32_t workbenchId, const std::vector<Inventory::Entry>& heldBack = {})
{
  // THORNSWOOD PATCH (Thornswood #3161). heldBack is what the person's
  // crafts still being worked will take, so a new order counts only what is
  // left over after them.
  std::map<uint32_t, uint64_t> needed;
  // Thornswood #4608: the stacks this craft names, and the ones the crafts
  // still being worked name, each with its count. The count is summed in 64
  // bits beside the stack, since several entries can name one stack and
  // their sum can pass what Entry::count holds (Thornswood #8355).
  struct NamedStack
  {
    Inventory::Entry stack;
    uint64_t count = 0;
  };
  std::vector<NamedStack> stacks;
  std::vector<NamedStack> heldStacks;
  auto addStack = [](std::vector<NamedStack>& to,
                     const Inventory::Entry& entry) {
    for (auto& named : to) {
      if (named.stack.EqualExceptCount(entry)) {
        named.count += entry.count;
        return;
      }
    }
    to.push_back({ entry, entry.count });
  };
  for (const auto& entry : entries) {
    if (entry.name) {
      addStack(stacks, entry);
    } else {
      needed[entry.baseId] += entry.count;
    }
  }
  for (const auto& entry : heldBack) {
    if (entry.name) {
      addStack(heldStacks, entry);
      continue;
    }
    auto it = needed.find(entry.baseId);
    if (it != needed.end()) {
      it->second += entry.count;
    }
  }

  // Each named stack is the pack's, after what the crafts being worked take
  // off it, and what both take is held back from a plain input's named pass.
  std::map<uint32_t, uint64_t> namedTaken;
  for (const auto& [stack, count] : heldStacks) {
    namedTaken[stack.baseId] +=
      std::min<uint64_t>(count, StackCount(me.GetInventory(), stack));
  }
  for (const auto& [stack, count] : stacks) {
    const uint64_t has = StackCount(me.GetInventory(), stack);
    uint64_t held = 0;
    for (const auto& other : heldStacks) {
      if (other.stack.EqualExceptCount(stack)) {
        held += other.count;
      }
    }
    if (has < held + count) {
      spdlog::warn("CraftService - actor {:#x} holds {} of {:#x} named \"{}\" "
                   "with {} held back for crafts being worked, but the craft "
                   "names {}, so it is refused without asking the gamemode",
                   me.GetFormId(), has, stack.baseId, *stack.name, held,
                   count);
      return std::nullopt;
    }
    namedTaken[stack.baseId] += count;
  }

  const auto containers = me.GetOpenBenchStock(workbenchId);
  std::vector<CraftEvent::StockDraw> draws;
  for (const auto& [baseId, count] : needed) {
    uint64_t lacking = count;
    std::vector<uint64_t> parts(containers.size(), 0);
    for (bool named : { false, true }) {
      uint64_t inPack = TakeableCount(me.GetInventory(), baseId, named);
      if (named) {
        inPack -= std::min(inPack, namedTaken[baseId]);
      }
      lacking -= std::min(lacking, inPack);
      for (size_t i = 0; i < containers.size() && lacking; ++i) {
        const uint64_t part = std::min(
          lacking,
          TakeableCount(containers[i]->GetInventory(), baseId, named));
        parts[i] += part;
        lacking -= part;
      }
    }
    if (lacking) {
      spdlog::warn("CraftService - actor {:#x} and the bench's stock hold {} "
                   "of {:#x}, but the craft needs {}, so it is refused "
                   "without asking the gamemode",
                   me.GetFormId(), count - lacking, baseId, count);
      return std::nullopt;
    }
    for (size_t i = 0; i < containers.size(); ++i) {
      if (!parts[i]) {
        continue;
      }
      const Inventory::Entry wanted(baseId, static_cast<uint32_t>(parts[i]));
      for (auto& piece :
           containers[i]->GetInventory().ResolveRemoval({ wanted })) {
        draws.push_back({ containers[i]->GetFormId(), piece });
      }
    }
  }
  return draws;
}

/*
  THORNSWOOD PATCH (Thornswood #3163). Every input the craft takes, by the
  stack it comes off: the pack's part resolved the way PlanInputs counted it
  (Inventory::ResolveRemoval, the plain stack first), then each part the
  bench's stock gives. This is CraftEvent's seventh argument, so a named
  input reaches the gamemode with its name. nullopt when the pack no longer
  holds its part, which refuses the craft without asking the gamemode.
*/
std::optional<std::vector<Inventory::Entry>> InputsTaken(
  const MpActor& me, const std::vector<Inventory::Entry>& entries,
  const std::vector<CraftEvent::StockDraw>& draws)
{
  std::map<uint32_t, uint64_t> fromStock;
  for (const auto& draw : draws) {
    fromStock[draw.entry.baseId] += draw.entry.count;
  }
  // Thornswood #4608: a named stack is the pack's alone, and goes first, so
  // a plain input of the same record falls back on what is left of the
  // named stacks after it.
  std::vector<Inventory::Entry> fromPack;
  for (const auto& entry : entries) {
    if (entry.name) {
      fromPack.push_back(entry);
    }
  }
  for (const auto& entry : entries) {
    if (entry.name) {
      continue;
    }
    auto& stock = fromStock[entry.baseId];
    const uint64_t part = std::min<uint64_t>(entry.count, stock);
    stock -= part;
    if (entry.count > part) {
      Inventory::Entry rest = entry;
      rest.count = static_cast<uint32_t>(entry.count - part);
      fromPack.push_back(rest);
    }
  }
  try {
    auto taken = me.GetInventory().ResolveRemoval(fromPack);
    for (const auto& draw : draws) {
      taken.push_back(draw.entry);
    }
    return taken;
  } catch (const std::exception& e) {
    spdlog::warn("CraftService - actor {:#x} does not hold what the craft "
                 "needs ({}), so it is refused without asking the gamemode",
                 me.GetFormId(), e.what());
    return std::nullopt;
  }
}
}

CraftService::CraftService(PartOne& partOne_)
  : partOne(partOne_)
{
}

namespace {
// Thornswood #4608: an input is its record, its count and, when it names
// one, its stack's name. Nothing else the client sends about it is kept.
Inventory WhatClientMaySay(const Inventory& sent)
{
  Inventory res;
  for (const auto& entry : sent.entries) {
    Inventory::Entry input(entry.baseId, entry.count);
    if (entry.name && !entry.name->empty()) {
      input.name = entry.name;
    }
    res.entries.push_back(input);
  }
  return res;
}
}

void CraftService::OnCraftItem(
  const RawMessageData& rawMsgData, const Inventory& inputObjectsSent,
  uint32_t workbenchId, uint32_t resultObjectId,
  const std::optional<Inventory::Made>& resultPotion,
  const std::optional<Inventory::MadeEnchantment>& resultEnchantment,
  std::optional<float> resultMaxCharge)
{
  const Inventory inputObjects = WhatClientMaySay(inputObjectsSent);
  const Claimed claimed{ resultPotion, resultEnchantment, resultMaxCharge };
  spdlog::info("User {} tries to craft {:#x} on workbench {:#x}",
               rawMsgData.userId, resultObjectId, workbenchId);

  MpActor* me = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!me) {
    return spdlog::error("Unable to craft without Actor attached");
  }

  /*
    THORNSWOOD PATCH. A craft that does not go through sends the client its
    inventory back.

    The game makes the thing before the server hears about it. By the time
    this runs, the client has already taken the materials out of the pack,
    put the result in, and is showing that. So when the server does not carry
    the craft out, for any reason, the person is left looking at an item the
    server does not have, and missing materials the server still has, until
    the client next puts the server's last inventory back.

    So every way out of a craft that is not a success ends here: a bench that
    is not a bench, the gamemode saying no, and the removal that throws
    because the server does not hold what the client says went in (that
    removal changes nothing unless all of it succeeds, see
    Inventory::RemoveItems). What is sent is the server's own inventory, in
    the same message every other change to it sends. Nothing is added or
    taken away here; the client is only told what is true. An exception still
    goes on up once the inventory is sent, so it is logged where and how it
    always was. This does not make a refused craft succeed.

    HOW LITTLE THIS CHANGES ON THE SCREEN, read off the client code rather
    than assumed. The client puts the server's inventory back in one place,
    the update handler in remoteServer.ts. That handler does nothing while
    the Crafting Menu (or the inventory, container, favourites or magic menu)
    is open, and otherwise runs at most once every five seconds, counted from
    the last time it ran. Since it never runs with a menu open, the five
    seconds are always up once a menu has been open that long. Before this
    patch, then, a refused craft was already undone on the first frame after
    the Crafting Menu closed whenever the menu had been open five seconds or
    more, which is nearly always. This message cannot bring that forward,
    because nothing is applied with the menu open. What it changes is the
    short case: a menu closed less than five seconds after it opened is now
    put right on that first frame too, instead of up to five seconds later.

    It made no difference to the case that prompted it. A tester on the dev
    server on 23 September: "Made a helmet twice only got one" (Thornswood
    To Do 347). At 20:46:05 the first helmet was refused on the inventory
    check ("Source inventory doesn't have enough 0x1be1a"). The forge was
    used at 20:45:14; the correction, which cannot run with the menu open,
    came at 20:46:09; and the forge was used again at 20:46:18, so the person
    had left it in between. The menu had been open for most of a minute, and
    the helmet was taken back on the first frame after it closed, with or
    without this.

    The line at 20:46:09, "craft 0x5ace4" with the helmet as its one input,
    was not the person doing anything with the helmet. It was that
    correction, run while the character was still seated at the forge.
    craftService.ts on the client counts everything that goes out of the
    pack while the character is at a piece of furniture as an input, and the
    next thing that comes in as the result, and applyInventory makes its
    removals first. So taking the phantom helmet out and putting the iron
    ingots back went to the server as a craft of an ingot from the helmet,
    which the server did not hold and refused.

    THE CLIENT HALF LANDED LATER. The first version of this comment said
    that in the short case the correction now runs while the character is
    still seated and so is read as a craft, and that the fix for that is on
    the client. It is: fork commit 9732d2cc (Thornswood #523) counts a
    craft only while the Crafting Menu is open and clears the streak when
    that menu opens and when it closes, and the client never applies the
    server's inventory while that menu is open. So the inventory this sends
    is applied after the menu closes and is not read as a craft, in the
    short case or the long one.
  */
  /*
    THORNSWOOD PATCH (Thornswood #3161). A CRAFT TAKES TIME AT THE BENCH.

    Patrick, 22 Oct 2026: small 1 s, medium 5 s, large 15 s, with an
    animation, and moving away stops it. onCraftWork is asked first, with
    onCraft's own arguments, and names the time. The craft is then held:
    the bench's own working animation plays while the person stays in its
    menu, and when the time is up onCraft is asked, the inputs are taken and
    the output given, all in CraftItem, exactly as a craft made at once. A
    person's crafts are worked one after another, in the order pressed.

    The client hides the item it made the moment the craft is sent (the
    client's craftService.ts), so nothing appears before it is made, and puts
    it back when this says it was made (SendMade). Leaving the bench closes
    its menu, which the client says (StopWork); the crafts still being worked
    stop there, and since nothing was taken the person's inventory, sent
    back once the menu is closed, still holds every input.

    No time named, which is every craft under a gamemode with no onCraftWork
    handler, is a craft made now, as it always was.
  */
  bool crafted = false;
  Made made;
  try {
    std::vector<Inventory::Entry> takes;
    auto time = AskWorkTime(me, inputObjects, workbenchId, resultObjectId,
                            claimed, takes);
    if (time && time->count() > 0) {
      auto& orders = work[me->GetFormId()];
      Order order;
      order.id = nextOrderId++;
      order.userId = rawMsgData.userId;
      order.inputObjects = inputObjects;
      order.workbenchId = workbenchId;
      order.resultObjectId = resultObjectId;
      order.claimed = claimed;
      order.time = *time;
      order.takes = std::move(takes);
      orders.push_back(std::move(order));
      spdlog::info("CraftService::OnCraftItem - actor {:#x}'s craft of {:#x} "
                   "takes {} ms, {} craft(s) before it",
                   me->GetFormId(), resultObjectId, time->count(),
                   orders.size() - 1);
      if (orders.size() == 1) {
        StartNextOrder(me->GetFormId());
      }
      return;
    }
    if (time) {
      crafted = CraftItem(me, inputObjects, workbenchId, resultObjectId,
                          claimed, &made);
    }
  } catch (const std::exception& e) {
    SendInventoryBack(me, workbenchId, resultObjectId, e.what());
    throw;
  }

  if (!crafted) {
    SendInventoryBack(me, workbenchId, resultObjectId, "it was refused");
    return;
  }
  SendMade(rawMsgData.userId, made);
}

std::optional<std::chrono::milliseconds> CraftService::AskWorkTime(
  MpActor* me, const Inventory& inputObjects, uint32_t workbenchId,
  uint32_t resultObjectId, const Claimed& claimed,
  std::vector<Inventory::Entry>& takes)
{
  auto craft = WorkOut(me, inputObjects, workbenchId, resultObjectId, claimed);
  if (!craft) {
    return std::nullopt;
  }

  // What the person's earlier crafts, still being worked, will take.
  std::vector<Inventory::Entry> heldBack;
  auto it = work.find(me->GetFormId());
  if (it != work.end()) {
    for (const auto& order : it->second) {
      heldBack.insert(heldBack.end(), order.takes.begin(), order.takes.end());
    }
  }
  if (!PlanInputs(*me, craft->entries, workbenchId, heldBack)) {
    return std::nullopt;
  }

  CraftWorkEvent workEvent(me, craft->outputBaseId, craft->outputCount,
                           craft->recipeId, craft->entries, workbenchId,
                           craft->effects);
  if (!workEvent.Fire(me->GetParent())) {
    spdlog::info("The gamemode refused to start the craft of {:#x}",
                 resultObjectId);
    return std::nullopt;
  }
  takes = craft->entries;
  return workEvent.GetWorkTime();
}

void CraftService::StartNextOrder(uint32_t actorId)
{
  auto it = work.find(actorId);
  if (it == work.end()) {
    return;
  }
  if (it->second.empty()) {
    work.erase(it);
    return;
  }
  const Order& order = it->second.front();
  const uint64_t orderId = order.id;
  partOne.worldState.SetTimer(order.time).Then(
    [this, actorId, orderId](Viet::Void) { FinishOrder(actorId, orderId); });
}

void CraftService::FinishOrder(uint32_t actorId, uint64_t orderId)
{
  auto it = work.find(actorId);
  if (it == work.end() || it->second.empty() ||
      it->second.front().id != orderId) {
    // Stopped (StopWork) before its time was up.
    return;
  }
  Order order = std::move(it->second.front());
  it->second.pop_front();

  MpActor* me = partOne.serverState.ActorByUser(order.userId);
  if (!me || me->GetFormId() != actorId) {
    spdlog::info("CraftService::FinishOrder - actor {:#x} is no longer "
                 "user {}'s, so their crafts stop",
                 actorId, order.userId);
    work.erase(actorId);
    return;
  }

  bool crafted = false;
  Made made;
  try {
    if (!AtBench(*me, order.workbenchId)) {
      spdlog::info("CraftService::FinishOrder - actor {:#x} moved away from "
                   "bench {:#x}, so {} craft(s) stop and nothing is taken",
                   actorId, order.workbenchId, it->second.size() + 1);
      work.erase(actorId);
      SendInventoryBack(me, order.workbenchId, order.resultObjectId,
                        "they moved away from the bench");
      return;
    }
    crafted = CraftItem(me, order.inputObjects, order.workbenchId,
                        order.resultObjectId, order.claimed, &made);
  } catch (const std::exception& e) {
    // A timer has nobody above it to throw to, so this is where the reason
    // is said; the inventory goes back as for any craft that failed.
    spdlog::error("CraftService::FinishOrder - the craft of {:#x} on "
                  "workbench {:#x} threw: {}",
                  order.resultObjectId, order.workbenchId, e.what());
  }

  if (crafted) {
    SendMade(order.userId, made);
  } else {
    SendInventoryBack(me, order.workbenchId, order.resultObjectId,
                      "it was refused when its time was up");
  }

  // The gamemode's onCraft may have done anything, StopWork included, so the
  // queue is looked up again rather than trusted.
  StartNextOrder(actorId);
}

bool CraftService::AtBench(const MpActor& me, uint32_t workbenchId)
{
  auto& form = partOne.worldState.LookupFormById(workbenchId);
  auto bench = dynamic_cast<MpObjectReference*>(form.get());
  if (!bench) {
    return false;
  }
  if (bench->GetCellOrWorld() != me.GetCellOrWorld()) {
    return false;
  }
  return (bench->GetPos() - me.GetPos()).Length() <= kWorkReach;
}

bool CraftService::IsBenchBlocked(uint32_t workbenchId)
{
  auto& form = partOne.worldState.LookupFormById(workbenchId);
  auto bench = dynamic_cast<MpObjectReference*>(form.get());
  return bench && bench->IsActivationBlocked();
}

void CraftService::StopWork(Networking::UserId userId)
{
  MpActor* me = partOne.serverState.ActorByUser(userId);
  if (!me) {
    return;
  }
  auto it = work.find(me->GetFormId());
  if (it == work.end()) {
    return;
  }
  spdlog::info("CraftService::StopWork - actor {:#x} left the bench, so {} "
               "craft(s) stop and nothing is taken",
               me->GetFormId(), it->second.size());
  work.erase(it);
}

size_t CraftService::GetWorkCount(uint32_t actorId) const
{
  auto it = work.find(actorId);
  return it == work.end() ? 0 : it->second.size();
}

std::optional<std::vector<uint32_t>> CraftService::DisenchantEffects(
  const espm::CombineBrowser& br, uint32_t baseId)
{
  const auto piece = br.LookupById(baseId);
  if (!piece.rec) {
    return std::nullopt;
  }
  uint32_t localEnchantment = 0;
  if (piece.rec->GetType() == "WEAP") {
    localEnchantment = reinterpret_cast<const espm::WEAP*>(piece.rec)
                         ->GetData(cache)
                         .enchantmentFormId;
  } else if (piece.rec->GetType() == "ARMO") {
    localEnchantment = reinterpret_cast<const espm::ARMO*>(piece.rec)
                         ->GetData(cache)
                         .enchantmentFormId;
  } else {
    return std::nullopt;
  }
  if (!localEnchantment) {
    return std::nullopt;
  }
  const auto ench = br.LookupById(piece.ToGlobalId(localEnchantment));
  if (!ench.rec || ench.rec->GetType() != "ENCH") {
    return std::nullopt;
  }
  std::vector<uint32_t> effects;
  for (const auto& effect :
       reinterpret_cast<const espm::ENCH*>(ench.rec)->GetData(cache).effects) {
    const uint32_t id = ench.ToGlobalId(effect.effectId);
    const auto mgef = br.LookupById(id).rec;
    if (!mgef || mgef->GetType() != "MGEF") {
      return std::nullopt;
    }
    if (std::find(effects.begin(), effects.end(), id) == effects.end()) {
      effects.push_back(id);
    }
  }
  if (effects.empty()) {
    return std::nullopt;
  }
  return effects;
}

bool CraftService::IsEnchanter(uint32_t workbenchId)
{
  auto& form = partOne.worldState.LookupFormById(workbenchId);
  auto bench = dynamic_cast<MpObjectReference*>(form.get());
  if (!bench) {
    return false;
  }
  auto& br = partOne.worldState.GetEspm().GetBrowser();
  const auto base = br.LookupById(bench->GetBaseId());
  if (!base.rec ||
      (base.rec->GetType() != "FURN" && base.rec->GetType() != "ACTI")) {
    return false;
  }
  // The arcane enchanter's furniture (CraftingEnchantingWorkbench) carries
  // WICraftingEnchanting, the keyword the game's own enchanting perks and
  // recipes test; isEnchanting on it is only the animation, which other
  // furniture borrows. The Dragonborn staff enchanter shares the menu but
  // cannot disenchant, and carries DLC2StaffEnchanter.
  bool enchanting = false;
  for (uint32_t keywordId : base.GetGlobalKeywordIds(cache)) {
    const auto keyword = br.LookupById(keywordId).rec;
    const char* editorId = keyword ? keyword->GetEditorId(cache) : nullptr;
    if (!editorId) {
      continue;
    }
    if (std::strcmp(editorId, "DLC2StaffEnchanter") == 0) {
      return false;
    }
    if (std::strcmp(editorId, "WICraftingEnchanting") == 0) {
      enchanting = true;
    }
  }
  return enchanting;
}

bool CraftService::Disenchant(Networking::UserId userId, uint32_t workbenchId,
                              uint32_t baseId)
{
  MpActor* me = partOne.serverState.ActorByUser(userId);
  if (!me) {
    spdlog::error("CraftService::Disenchant - user {} has no actor", userId);
    return false;
  }
  if (!AtBench(*me, workbenchId) || !IsEnchanter(workbenchId)) {
    spdlog::warn("CraftService::Disenchant - actor {:#x} is not at an arcane "
                 "enchanter ({:#x}), so the disenchant of {:#x} is refused",
                 me->GetFormId(), workbenchId, baseId);
    return false;
  }
  // THORNSWOOD PATCH (Thornswood #9072). A blocked bench cannot be used,
  // as in WorkOut.
  if (IsBenchBlocked(workbenchId)) {
    spdlog::warn("CraftService::Disenchant - enchanter {:#x} has its "
                 "activation blocked, so actor {:#x}'s disenchant of {:#x} "
                 "is refused",
                 workbenchId, me->GetFormId(), baseId);
    return false;
  }
  auto& br = partOne.worldState.GetEspm().GetBrowser();
  auto effects = DisenchantEffects(br, baseId);
  if (!effects) {
    spdlog::warn("CraftService::Disenchant - {:#x} carries no enchantment of "
                 "its own, so actor {:#x}'s disenchant is refused",
                 baseId, me->GetFormId());
    return false;
  }
  std::vector<Inventory::Entry> piece;
  try {
    piece = me->GetInventory().ResolveRemoval({ Inventory::Entry(baseId, 1) });
  } catch (const std::exception& e) {
    spdlog::warn("CraftService::Disenchant - actor {:#x} holds no plain "
                 "{:#x} ({}), so the disenchant is refused",
                 me->GetFormId(), baseId, e.what());
    return false;
  }
  me->RemoveItems(piece);
  me->LearnEnchantments(*effects);
  std::vector<std::string> learned;
  for (uint32_t id : *effects) {
    learned.push_back(fmt::format("{:#x}", id));
  }
  spdlog::info("CraftService::Disenchant - actor {:#x} disenchanted {:#x} and "
               "learned {}",
               me->GetFormId(), baseId, fmt::join(learned, ", "));
  return true;
}

void CraftService::SendMade(Networking::UserId userId, const Made& made)
{
  nlohmann::json content{ { "customPacketType", "craftMade" },
                          { "baseId", made.baseId },
                          { "count", made.count } };
  if (made.contents) {
    // Thornswood #1649: the same text an inventory entry carries as `made`.
    JsonOutputArchive ar;
    ar.Serialize("made", *made.contents);
    content["made"] = std::move(ar.j["made"]);
  }
  if (made.enchantment) {
    // Thornswood #4513: the piece goes back enchanted, the way an inventory
    // entry carries it.
    JsonOutputArchive ar;
    auto enchantment = *made.enchantment;
    ar.Serialize("madeEnchantment", enchantment);
    content["madeEnchantment"] = std::move(ar.j["madeEnchantment"]);
    content["enchantmentId"] = Inventory::MadeEnchantmentId(enchantment);
    if (made.maxCharge) {
      content["maxCharge"] = *made.maxCharge;
    }
  }
  if (made.name) {
    // Thornswood #4608: the name the craft gave it (craftOutput), such as
    // the enchanted piece keeping "Iron Sword (85%)", so the piece put back
    // in the open menu is named as the server holds it.
    content["name"] = *made.name;
  }
  partOne.SendCustomPacket(userId, content.dump());
}

void CraftService::SendInventoryBack(MpActor* me, uint32_t workbenchId,
                                     uint32_t resultObjectId,
                                     const std::string& why)
{
  spdlog::warn("CraftService::OnCraftItem - the craft of {:#x} on workbench "
               "{:#x} did not go through ({}), so actor {:#x} is sent the "
               "inventory the server holds",
               resultObjectId, workbenchId, why, me->GetFormId());

  // A failure to send must not hide the reason the craft failed, which the
  // caller throws on as soon as this returns.
  try {
    me->SendInventoryUpdate();
  } catch (const std::exception& e) {
    spdlog::error("CraftService::OnCraftItem - could not send actor {:#x} its "
                  "inventory: {}",
                  me->GetFormId(), e.what());
  }
}

bool CraftService::CraftItem(
  MpActor* me, const Inventory& inputObjects, uint32_t workbenchId,
  uint32_t resultObjectId, const Claimed& claimed, Made* made)
{
  auto craft = WorkOut(me, inputObjects, workbenchId, resultObjectId, claimed);
  if (!craft) {
    return false;
  }

  auto stockDraws = PlanInputs(*me, craft->entries, workbenchId);
  if (!stockDraws) {
    return false;
  }
  auto taken = InputsTaken(*me, craft->entries, *stockDraws);
  if (!taken) {
    return false;
  }

  CraftEvent craftEvent(me, craft->outputBaseId, craft->outputCount,
                        craft->recipeId, *taken, workbenchId, craft->effects,
                        std::move(*stockDraws), craft->made,
                        craft->enchantment, craft->maxCharge);
  if (!craftEvent.Fire(me->GetParent())) {
    // THORNSWOOD PATCH: WorkOut has already logged "crafted" for a recipe by
    // the time the gamemode answers, so the log says when the answer was no.
    if (craft->recipeId) {
      spdlog::info("The gamemode refused the craft of {:#x}", resultObjectId);
    } else {
      spdlog::info("The gamemode refused the craft of {:#x} with no recipe",
                   craft->outputBaseId);
    }
    return false;
  }
  if (made) {
    made->baseId = craftEvent.GetOutputBaseId();
    made->count = craftEvent.GetOutputCount();
    made->contents = craftEvent.GetOutputMade();
    made->enchantment = craftEvent.GetOutputEnchantment();
    made->maxCharge =
      made->enchantment ? craftEvent.GetOutputMaxCharge() : std::nullopt;
    made->name = craftEvent.GetOutputName();
  }
  return true;
}

std::optional<CraftService::Craft> CraftService::WorkOut(
  MpActor* me, const Inventory& inputObjects, uint32_t workbenchId,
  uint32_t resultObjectId, const Claimed& claimed)
{
  auto& workbench =
    partOne.worldState.GetFormAt<MpObjectReference>(workbenchId);

  auto& br = partOne.worldState.GetEspm().GetBrowser();
  auto& cache = partOne.worldState.GetEspmCache();
  auto workbenchBase = br.LookupById(workbench.GetBaseId());

  // THORNSWOOD PATCH: checked before it is used rather than after. The type
  // check below used to dereference it first, which is a crash, not a
  // refusal.
  if (!workbenchBase.rec) {
    spdlog::error("Workbench ref without base object {:x}",
                  workbench.GetFormId());
    return std::nullopt;
  }

  bool isFurnitureOrActivator = workbenchBase.rec->GetType() == "FURN" ||
    workbenchBase.rec->GetType() == "ACTI";
  if (!isFurnitureOrActivator) {
    spdlog::error("Unable to use {} as workbench",
                  workbenchBase.rec->GetType().ToString());
    return std::nullopt;
  }

  /*
    THORNSWOOD PATCH (Thornswood #9072, upstream SkyMP issue 1609). A bench
    whose activation is blocked cannot be used.

    BlockActivation only stopped the press that seats someone at the bench
    (MpObjectReference::Activate skips ProcessActivateNormal). The craft that
    is the use of a bench comes in as its own message and never asked, so a
    client that named a blocked bench still crafted at it. This runs for the
    craft as it is asked for and again when a timed craft is made, so a bench
    blocked while somebody is working at it stops that work too.
  */
  if (workbench.IsActivationBlocked()) {
    spdlog::warn("CraftService - bench {:#x} has its activation blocked, so "
                 "actor {:#x}'s craft of {:#x} is refused",
                 workbenchId, me->GetFormId(), resultObjectId);
    return std::nullopt;
  }

  /*
    THORNSWOOD PATCH (Thornswood #4695). The bench's keywords by global id.

    GetKeywordIds gives a KWDA as the record holds it: each keyword by its
    own plugin's master list. ConsiderRecipeCandidate compares them with the
    recipe's bench keyword by global id, so a bench whose keyword is its own
    plugin's matched no recipe at all unless that plugin's place in the load
    order happened to equal its number of masters. Skyrim.esm's benches were
    fine, because its own ids are its global ids. Thornswood-Content.esp's
    woodworking bench was not: on the live server every craft at it, a flute
    from one log of firewood exactly as its recipe asks, came to the gamemode
    as a craft with no recipe ("Recipe not found, asking the gamemode", 26
    and 29 Nov 2026), so it was never worked as the recipe it was. Mapped
    through the base's own plugin by LookupResult::GetGlobalKeywordIds
    (#8116).
  */
  std::vector<uint32_t> workbenchKeywordIds =
    workbenchBase.GetGlobalKeywordIds(cache);

  auto recipesList =
    FindRecipe(me, workbenchKeywordIds, br, inputObjects, resultObjectId);

  if (recipesList.empty()) {
    /*
      THORNSWOOD PATCH. A craft with no recipe is asked about rather than
      dropped.

      ALCHEMY AND ENCHANTING HAVE NO COBJ RECORD AT ALL. A potion is worked
      out from the effects the ingredients share, inside a menu, with nothing
      in the files to match against, and enchanting is the same shape. So
      FindRecipe comes back empty for every brew and every enchantment, and
      what happened next was this log line and nothing else: the inputs were
      never removed and the output was never added, so the potion the person
      watched themselves make was undone by the next inventory the server
      sent. Measured by reading this file on 21 September, after
      Check-Balance.ps1 reported "the Alchemist owns no recipe in this build
      at all, so there is nothing for anybody to supply it". Two of the eight
      professions could be picked and could make nothing.

      THE GAMEMODE DECIDES, NOT THIS. Without a COBJ there is no record to
      check the claim against, so the server is taking the client's word for
      what went in and what came out. That is exactly why this asks instead
      of acting: recipeId is 0 to say there was no recipe, the bench is
      named, and mp.onCraft returning false refuses it and costs the person
      nothing. A gamemode that does not answer, or answers false, leaves
      behaviour exactly as it was before this patch.

      OnFireSuccess needs no recipe either: it removes the entries and adds
      the output from the event's own data, which is all a brew has.
    */
    spdlog::info(
      "Recipe not found, asking the gamemode: inputObjects={}, "
      "workbenchId={:#x}, resultObjectId={:#x}",
      inputObjects.ToJson().dump(), workbenchId, resultObjectId);

    /*
      THORNSWOOD PATCH (Thornswood #1389). A brew names its effects.

      The gamemode holds the mixtures list (docs/systems/mixtures.md, MIXTURES
      in game/gamemode.js) and refuses a brew that carries an effect off it,
      but it can only ask the list when it is told the effects, and a brewed
      bottle is a runtime form the server has no record of. The effects are
      not the client's to claim: they follow from the ingredients, which the
      check above has just found in the server's own inventory, by the game's
      rule. So they are worked out here and handed over as the sixth
      argument. An enchantment has no ingredient in it: its effects are the
      ones the client read off the piece, named below once MadeEnchantment
      has checked them (#4579). The ingredients are
      found in the server's inventory by CraftItem and AskWorkTime, before
      the gamemode hears of the brew.
    */
    auto effects = BrewEffects(br, inputObjects);
    if (effects) {
      spdlog::info("A brew of {} carries the effects {}",
                   inputObjects.ToJson().dump(), fmt::join(*effects, ","));
    }

    /*
      THORNSWOOD PATCH (Thornswood #1649). A brewed bottle is kept as what is
      in it, never by the id the brewing game gave it.

      resultObjectId is a runtime form (above 0xff000000) that only the
      brewing client's session has. Kept as it was, the next session's game
      finds nothing under that id, or some other form it made, and the
      server, having no record of it, could not tell what drinking it does,
      so it never took the bottle out of the pack or raised onEatItem. So a
      brew comes with what the client read off the bottle (resultPotion),
      MadePotion checks it against the effects worked out above, and the
      pack gets the bottle by its contents under Inventory::MadeBaseId. A
      brew without a believable description is refused before the gamemode
      is asked, onCraftWork included (WorkOut runs before either), the same
      as any craft that cannot go through: nothing session-only is put in a
      pack.
    */
    std::optional<Inventory::Made> made;
    uint32_t resultBaseId = resultObjectId;
    if (effects) {
      made = MadePotion(br, inputObjects, *effects, claimed.potion);
      if (!made) {
        spdlog::warn("CraftService - the brew of {} came without a "
                     "description of the bottle that matches its "
                     "ingredients, so it is refused",
                     inputObjects.ToJson().dump());
        return std::nullopt;
      }
      resultBaseId = Inventory::MadeBaseId(*made);
      spdlog::info("The bottle {:#x} the client brewed is kept as {:#x}: {}",
                   resultObjectId, resultBaseId, Inventory::Canonical(*made));
    }

    /*
      THORNSWOOD PATCH (Thornswood #4513). An enchanted piece is kept with
      the enchantment that went on it, never with the id the enchanting game
      gave that enchantment.

      The enchantment is a runtime form (above 0xff000000) that only the
      enchanting client's session has, and the craft used to come with
      nothing but the piece's base id, so the piece went into the pack plain
      and came back plain. Now the craft comes with what the client read off
      the piece (resultEnchantment), MadeEnchantment checks it, and the piece
      goes in carrying it, named by Inventory::MadeEnchantmentId. An
      enchantment that is not believable is refused before the gamemode is
      asked, as a brew without a believable bottle is. A craft that names no
      enchantment is what it always was.
    */
    std::optional<Inventory::MadeEnchantment> enchantment;
    if (!effects && claimed.enchantment) {
      enchantment = MadeEnchantment(br, inputObjects, resultObjectId, claimed);
      if (!enchantment) {
        spdlog::warn("CraftService - the enchantment of {:#x} from {} is not "
                     "one the game could have made, so it is refused",
                     resultObjectId, inputObjects.ToJson().dump());
        return std::nullopt;
      }
      spdlog::info("The enchantment on {:#x} is kept as {:#x}: {}",
                   resultObjectId,
                   Inventory::MadeEnchantmentId(*enchantment),
                   Inventory::Canonical(*enchantment));
      /*
        THORNSWOOD PATCH (Thornswood #4579). And its effects are named to
        the gamemode, as a brew's are, for the same reason: the gamemode's
        enchantments list (docs/systems/enchantments.md, ENCHANTMENTS in
        game/gamemode.js) refuses a craft that carries an effect off it,
        and can only ask the list when it is told the effects. They are the
        ones MadeEnchantment has just checked, in its order.
      */
      effects.emplace();
      for (const auto& effect : enchantment->effects) {
        effects->push_back(effect.effectId);
      }
    }

    Craft craft;
    craft.entries = inputObjects.entries;
    craft.outputBaseId = resultBaseId;
    craft.outputCount = 1;
    craft.recipeId = 0;
    craft.effects = std::move(effects);
    craft.made = std::move(made);
    if (enchantment) {
      craft.maxCharge = enchantment->weapon ? claimed.maxCharge : std::nullopt;
    }
    craft.enchantment = std::move(enchantment);
    return craft;
  }

  if (recipesList.size() > 1) {
    spdlog::warn("Found more than 1 recipe ({}), using the 1st one",
                 recipesList.size());
  }

  return CraftFromRecipe(
    me, reinterpret_cast<const espm::COBJ*>(recipesList[0].rec), cache, br,
    recipesList[0].fileIdx);
}

std::optional<std::vector<uint32_t>> CraftService::BrewEffects(
  const espm::CombineBrowser& br, const Inventory& inputObjects)
{
  std::vector<uint32_t> firstNamed;
  std::map<uint32_t, int> carriedBy;
  std::set<uint32_t> ingredientsSeen;
  bool anyIngredient = false;

  for (const auto& entry : inputObjects.entries) {
    // Two of one ingredient is still one ingredient's effects.
    if (!ingredientsSeen.insert(entry.baseId).second) {
      continue;
    }
    auto lookup = br.LookupById(entry.baseId);
    const auto* ingredient = espm::Convert<espm::INGR>(lookup.rec);
    if (!ingredient) {
      continue;
    }
    anyIngredient = true;

    std::set<uint32_t> carried;
    for (const auto& effect : ingredient->GetData(cache).effects) {
      const uint32_t mgef = lookup.ToGlobalId(effect.effectId);
      if (!carried.insert(mgef).second) {
        continue;
      }
      if (carriedBy[mgef]++ == 0) {
        firstNamed.push_back(mgef);
      }
    }
  }

  if (!anyIngredient) {
    return std::nullopt;
  }

  std::vector<uint32_t> shared;
  for (uint32_t mgef : firstNamed) {
    if (carriedBy[mgef] >= 2) {
      shared.push_back(mgef);
    }
  }
  return shared;
}

std::optional<Inventory::Made> CraftService::MadePotion(
  const espm::CombineBrowser& br, const Inventory& inputObjects,
  const std::vector<uint32_t>& effects,
  const std::optional<Inventory::Made>& claimed)
{
  if (!claimed || effects.empty() ||
      claimed->effects.size() != effects.size() ||
      claimed->name.size() > 256) {
    return std::nullopt;
  }

  // The strongest value any ingredient in the brew has for each effect.
  struct Base
  {
    float magnitude = 0.f;
    uint32_t area = 0;
    uint32_t duration = 0;
  };
  std::map<uint32_t, Base> base;
  std::set<uint32_t> ingredientsSeen;
  for (const auto& entry : inputObjects.entries) {
    if (!ingredientsSeen.insert(entry.baseId).second) {
      continue;
    }
    auto lookup = br.LookupById(entry.baseId);
    const auto* ingredient = espm::Convert<espm::INGR>(lookup.rec);
    if (!ingredient) {
      continue;
    }
    for (const auto& effect : ingredient->GetData(cache).effects) {
      auto& b = base[lookup.ToGlobalId(effect.effectId)];
      b.magnitude = std::max(b.magnitude, effect.magnitude);
      b.area = std::max(b.area, effect.areaOfEffect);
      b.duration = std::max(b.duration, effect.duration);
    }
  }

  const std::set<uint32_t> expected(effects.begin(), effects.end());
  std::set<uint32_t> named;
  Inventory::Made made = *claimed;
  for (const auto& effect : made.effects) {
    if (!expected.count(effect.effectId) ||
        !named.insert(effect.effectId).second) {
      return std::nullopt;
    }
    const Base& b = base[effect.effectId];
    const auto limit = [](double value) {
      return std::max(value, 1.0) * static_cast<double>(kMadeScaleLimit);
    };
    if (!std::isfinite(effect.magnitude) || effect.magnitude < 0.f ||
        effect.magnitude > limit(b.magnitude) ||
        effect.duration > limit(b.duration) || effect.area > limit(b.area)) {
      return std::nullopt;
    }
  }
  Inventory::Round(made);
  return made;
}

/*
  THORNSWOOD (the Server Mechanics package's recipe editor). A recipe the
  gamemode edited (WorldState::runtimeCrafting, ScampServer's
  setCraftingEditorOverrides) is matched, placed at its bench and worked as
  edited: its inputs, its output and count, its bench keyword, and whether
  it is made at all. Its record is never changed. Ids in an edited recipe
  are global already.
*/
const RuntimeCrafting::Recipe* CraftService::EditedRecipeOf(
  const espm::LookupResult& lookupRes) const
{
  if (!lookupRes.rec) return nullptr;
  return partOne.worldState.runtimeCrafting.Find(
    lookupRes.ToGlobalId(lookupRes.rec->GetId()));
}

bool CraftService::RecipeItemsMatch(const espm::LookupResult& lookupRes,
                                    const Inventory& inputObjects,
                                    uint32_t resultObjectId)
{
  if (const auto* edited = EditedRecipeOf(lookupRes)) {
    if (!edited->enabled || edited->output != resultObjectId) {
      return false;
    }
    for (const auto& entry : edited->inputs) {
      if (inputObjects.GetItemCount(entry.formId) != entry.count) {
        return false;
      }
    }
    return true;
  }

  auto recipe = reinterpret_cast<const espm::COBJ*>(lookupRes.rec);

  espm::CompressedFieldsCache dummyCache;
  auto recipeData = recipe->GetData(dummyCache);

  enum
  {
    ArmorTable = 0xadb78,
    SharpeningWheel = 0x88108
  };
  const bool isTemper = recipeData.benchKeywordId == ArmorTable ||
    recipeData.benchKeywordId == SharpeningWheel;
  if (isTemper) {
    return false;
  }

  auto thisInputObjects = recipeData.inputObjects;
  for (auto& entry : thisInputObjects) {
    auto formId = lookupRes.ToGlobalId(entry.formId);
    if (inputObjects.GetItemCount(formId) != entry.count) {
      return false;
    }
  }
  auto formId = lookupRes.ToGlobalId(recipeData.outputObjectFormId);
  if (formId != resultObjectId) {
    return false;
  }
  return true;
}

std::vector<espm::LookupResult> CraftService::FindRecipe(
  std::optional<MpActor*> me,
  std::optional<std::vector<uint32_t>> workbenchKeywordIds,
  const espm::CombineBrowser& br, const Inventory& inputObjects,
  uint32_t resultObjectId)
{
  if (allRecipes.empty()) {
    allRecipes = br.GetDistinctRecordsByType("COBJ");
  }

  std::vector<espm::LookupResult> candidatesConsideredUsable;

  for (auto& recipe : allRecipes) {
    if (!RecipeItemsMatch(recipe, inputObjects, resultObjectId)) {
      continue;
    }

    spdlog::info("CraftService::FindRecipe - Recipe candidate found: {:x}",
                 recipe.ToGlobalId(recipe.rec->GetId()));

    const bool canBeUsed =
      ConsiderRecipeCandidate(me, workbenchKeywordIds, recipe);
    if (canBeUsed) {
      candidatesConsideredUsable.push_back(recipe);
      spdlog::info("CraftService::FindRecipe - Recipe candidate usable");
    } else {
      spdlog::info("CraftService::FindRecipe - Recipe candidate not usable");
    }
  }

  return candidatesConsideredUsable;
}

bool CraftService::ConsiderRecipeCandidate(
  std::optional<MpActor*> me,
  std::optional<std::vector<uint32_t>> workbenchKeywordIds,
  const espm::LookupResult& lookupRes)
{
  auto cobj = reinterpret_cast<const espm::COBJ*>(lookupRes.rec);
  auto cobjData = cobj->GetData(cache);

  bool finalConsiderationResult = true;

  const auto* edited = EditedRecipeOf(lookupRes);
  if (me.has_value() && edited && edited->gates) {
    // An edited recipe's gates stand in for the record's conditions.
    if (!EditedRecipeGatesOpen(*me, *edited->gates)) {
      spdlog::info("CraftService::ConsiderRecipeCandidate - Edited recipe "
                   "gates are not open");
      finalConsiderationResult = false;
    }
  } else if (me.has_value()) {
    bool evalRes = EvaluateCraftRecipeConditions(*me, cobjData);
    if (!evalRes) {
      spdlog::info("CraftService::ConsiderRecipeCandidate - Craft recipe "
                   "conditions are not met");
      finalConsiderationResult = false;
    }
  } else {
    spdlog::info("CraftService::ConsiderRecipeCandidate - Actor not "
                 "specified, skipping conditions check");
  }

  if (workbenchKeywordIds.has_value()) {
    auto recipeBenchKeywordId = edited
      ? edited->station
      : lookupRes.ToGlobalId(cobjData.benchKeywordId);

    // Note: In the original game, setting the benchmark keyword to NONE
    // removes the recipe from all crafting stations.

    bool includes =
      std::any_of(workbenchKeywordIds->begin(), workbenchKeywordIds->end(),
                  [&](uint32_t id) { return id == recipeBenchKeywordId; });

    if (!includes) {
      std::vector<std::string> hexIds;
      hexIds.reserve(workbenchKeywordIds->size());
      for (auto id : *workbenchKeywordIds) {
        hexIds.push_back(fmt::format("{:x}", id));
      }

      spdlog::info("CraftService::ConsiderRecipeCandidate - Craft recipe "
                   "workbench keywords don't match: recipe one {:x} is not in "
                   "workbench ids {}",
                   recipeBenchKeywordId, fmt::join(hexIds, ", "));
      finalConsiderationResult = false;
    }

  } else {
    spdlog::info("CraftService::ConsiderRecipeCandidate - Workbench keyword "
                 "id not specified, skipping bench keyword id check");
  }

  return finalConsiderationResult;
}

CraftService::Craft CraftService::CraftFromRecipe(
  MpActor* me, const espm::COBJ* recipeUsed,
  espm::CompressedFieldsCache& cache, const espm::CombineBrowser& br,
  int espmIdx)
{
  auto recipeData = recipeUsed->GetData(cache);
  auto mapping = br.GetCombMapping(espmIdx);

  spdlog::info("Using craft recipe with EDID {} from espm file with index {}",
               recipeUsed->GetEditorId(cache), espmIdx);

  const auto recipeId = espm::utils::GetMappedId(recipeUsed->GetId(), *mapping);
  if (const auto* edited = partOne.worldState.runtimeCrafting.Find(recipeId)) {
    Craft craft;
    for (const auto& entry : edited->inputs) {
      craft.entries.push_back({ entry.formId, entry.count });
    }
    craft.outputBaseId = edited->output;
    craft.outputCount = edited->count;
    craft.recipeId = recipeId;
    spdlog::info("User formId={:#x} crafted {:#x} x{} by the edited recipe {:#x}",
                 me->GetFormId(), craft.outputBaseId, craft.outputCount,
                 recipeId);
    return craft;
  }

  Craft craft;
  for (auto& entry : recipeData.inputObjects) {
    auto formId = espm::utils::GetMappedId(entry.formId, *mapping);
    craft.entries.push_back({ formId, entry.count });
  }

  craft.outputBaseId =
    espm::utils::GetMappedId(recipeData.outputObjectFormId, *mapping);
  craft.outputCount = recipeData.outputCount;

  if (spdlog::should_log(spdlog::level::info)) {
    std::string s = fmt::format("User formId={:#x} crafted", me->GetFormId());
    for (const auto& entry : craft.entries) {
      s += fmt::format(" -{:#x} x{}", entry.baseId, entry.count);
    }
    s += fmt::format(" +{:#x} x{}", craft.outputBaseId, craft.outputCount);
    spdlog::info("{}", s);
  }

  craft.recipeId = espm::utils::GetMappedId(recipeUsed->GetId(), *mapping);
  return craft;
}

bool CraftService::EvaluateCraftRecipeConditions(
  MpActor* me, const espm::COBJ::Data& recipeData)
{
  std::vector<Condition> conditions;
  std::transform(recipeData.conditions.begin(), recipeData.conditions.end(),
                 std::back_inserter(conditions),
                 [&](const auto& ctda) { return Condition::FromCtda(ctda); });

  // TODO: aggressor and target terms are not relevant for crafting
  const MpActor& aggressor = *me;
  const MpActor& target = *me;

  bool evalRes_ = false;

  auto callback = [&](bool evalRes, std::vector<std::string>& strings) {
    evalRes_ = evalRes;

    if (!strings.empty()) {
      if (evalRes) {
        strings.insert(strings.begin(),
                       fmt::format("EvaluateConditions result is true"));
      } else {
        strings.insert(strings.begin(),
                       fmt::format("EvaluateConditions result is false"));
      }
    }
  };

  static const ConditionsEvaluatorSettings kDefaultSettings;

  static const ConditionFunctionMap kEmptyMap;

  auto worldState = me->GetParent();

  const ConditionsEvaluatorSettings& settings =
    worldState ? worldState->conditionsEvaluatorSettings : kDefaultSettings;

  const ConditionFunctionMap& conditionFunctionMap =
    worldState ? worldState->conditionFunctionMap : kEmptyMap;

  ConditionsEvaluator::EvaluateConditions(
    conditionFunctionMap, settings, ConditionsEvaluatorCaller::kCraft,
    conditions, aggressor, target, callback);

  return evalRes_;
}

std::optional<Inventory::MadeEnchantment> CraftService::MadeEnchantment(
  const espm::CombineBrowser& br, const Inventory& inputObjects,
  uint32_t resultObjectId, const Claimed& claimed)
{
  if (!claimed.enchantment) {
    return std::nullopt;
  }
  Inventory::MadeEnchantment enchantment = *claimed.enchantment;

  // The piece: a weapon or armour record, of the kind the enchantment says,
  // and one of the inputs.
  const auto piece = br.LookupById(resultObjectId).rec;
  if (!piece) {
    return std::nullopt;
  }
  const bool weapon = piece->GetType() == "WEAP";
  if ((!weapon && piece->GetType() != "ARMO") ||
      enchantment.weapon != weapon) {
    return std::nullopt;
  }
  bool pieceIn = false;
  bool soulGemIn = false;
  for (const auto& entry : inputObjects.entries) {
    if (entry.baseId == resultObjectId && entry.count > 0) {
      pieceIn = true;
    }
    const auto input = br.LookupById(entry.baseId).rec;
    if (input && input->GetType() == "SLGM" && entry.count > 0) {
      soulGemIn = true;
    }
  }
  if (!pieceIn || !soulGemIn) {
    return std::nullopt;
  }

  // One effect, or two with Twin Souls, each a magic effect named once.
  if (enchantment.effects.empty() || enchantment.effects.size() > 2) {
    return std::nullopt;
  }
  std::set<uint32_t> named;
  for (const auto& effect : enchantment.effects) {
    const auto mgef = br.LookupById(effect.effectId).rec;
    if (!mgef || mgef->GetType() != "MGEF" ||
        !named.insert(effect.effectId).second) {
      return std::nullopt;
    }
    if (!std::isfinite(effect.magnitude) || effect.magnitude < 0.f ||
        effect.magnitude > kEnchantMagnitudeLimit ||
        effect.area > kEnchantDurationLimit ||
        effect.duration > kEnchantDurationLimit) {
      return std::nullopt;
    }
  }

  // A weapon's charge, which armour has none of.
  if (weapon) {
    if (!claimed.maxCharge || !std::isfinite(*claimed.maxCharge) ||
        *claimed.maxCharge <= 0.f || *claimed.maxCharge > kMaxChargeLimit) {
      return std::nullopt;
    }
  } else if (claimed.maxCharge && *claimed.maxCharge != 0.f) {
    return std::nullopt;
  }

  Inventory::Round(enchantment);
  return enchantment;
}

bool CraftService::EditedRecipeGatesOpen(MpActor* me,
                                         const std::vector<uint32_t>& gates)
{
  // The professions state the gamemode keeps on the person
  // (ProfessionCraftingGates.h). A gate nobody knows, or a person with no
  // such state, stays shut.
  const auto professions = nlohmann::json::parse(
    me->GetDynamicFields().GetValueDump(kCraftingProfessionsProperty), nullptr,
    false);
  auto& browser = partOne.GetEspm().GetBrowser();
  for (const auto gate : gates) {
    const auto lookup = browser.LookupById(gate);
    if (!lookup.rec || lookup.rec->GetType() != "GLOB") return false;
    const auto value = ProfessionCraftingGateValue(
      lookup.rec->GetEditorId(cache), professions);
    if (!value || *value != 1.f) return false;
  }
  return true;
}
