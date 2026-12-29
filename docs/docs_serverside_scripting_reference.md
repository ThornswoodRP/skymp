# Serverside Scripting Reference

Server declares `mp` global variable that gives access to the whole API.
This page contains the list of `mp` object methods available to use in scripts.

## mp.makeProperty()

Creates a new property that would be attached to all instances of `MpActor` and `MpObjectReference`. Values are saved to database automatically. See [Properties System](docs_properties_system.md) for more information.

```typescript
/* Definition */
interface MakePropertyOptions {
  // If set to false, `updateOwner` would never be invoked
  // Player's client wouldn't see it's own value of this property
  // Reasonable for passwords and other secret values
  isVisibleByOwner: boolean;

  // If set to false, `updateNeighbor` would never be invoked
  // Player's client wouldn't see values of neighbor Actors/ObjectReferences
  isVisibleByNeighbors: boolean;

  // Body of functions that would be invoked on client every update.
  updateOwner: string; // For the PlayerCharacter
  updateNeighbor: string; // For each synchronized Actor/ObjectReference

  // Thornswood: leave out for false. If true, the value is kept for the
  // session of the person on the actor only: it is sent to games like any
  // other property, is never saved, and is forgotten when that person
  // disconnects or setUserActor moves them off the actor. For values built
  // from what is live, such as what other people share with them right now.
  // Needs isVisibleByOwner, and can be set on actors only.
  isSession?: boolean;
}

interface Mp {
  // ...
  makeProperty(propertyName: string, options: MakePropertyOptions): void;
  // ...
}

/* Usage */
mp.makeProperty("playerLevel", {
    isVisibleByOwner: true,
    isVisibleByNeighbors: false,
    updateOwner: "ctx.sp.Game.setPlayerLevel(ctx.value)"
    updateNeighbor: ""
});
```

## Atomic inventory and worn names

`mp.compareAndSetActorInventoryAndEquipment(actorId, expectedProfileId, change)`
compares the complete current inventory and equipment record, then changes
only their entry names in one live commit and one queued character snapshot.
The `change` contains `expectedInventory`, `replacementInventory`,
`expectedEquipment`, `replacementEquipment`, `expectedLifeGeneration` and
`expectedRuntimeIdentity`. Obtain the snapshots with `mp.get`, the life from
`mp.getNpcAIState`, and the process-local identity from
`mp.getActorRuntimeIdentity` before preparing the replacement.

The profile must be the current positive human profile. Stale profile, life,
runtime, inventory or equipment returns false. Every snapshot must round-trip
exactly through the native representation and fit within 128 KiB of serialized
JSON. Counts, order, item bases, all other extras, equipped spells and the
equipment counter remain equal. A changed worn name must identify one carried
stack by its original extras and match that same stack's replacement name.
This operation neither mints items nor edits the inventory receipt.

All allocations and the matching full save are prepared before either live
field changes. True means both fields are committed live and queued together;
it is not a durable storage acknowledgement. Publication failure after commit
is logged and returns true. A reliable equipment packet refreshes nearby
cached names at the same counter, without triggering a re-equip. The owner
applies name changes in place through the inventory update. Do not compensate
with a second write or an
add/remove loop. Unavailable bindings have no equivalent two-write fallback.

## Atomic character knowledge

`mp.compareAndSetActorPropertyAndSpells(actorId, expectedProfileId, change)`
compares and replaces a complete custom property and the actor's complete
learned-spell set in one live commit and one queued character snapshot.
`change` contains `name`, `expected`, `replacement`, `expectedLifeGeneration`,
`expectedRuntimeIdentity`, `expectedSpells` and `replacementSpells`.
Use the current process-local identity from `mp.getActorRuntimeIdentity()`.
Read the complete stored spell set with `mp.getActorLearnedSpells(actorId)`.
Papyrus `GetSpellCount` and `GetNthSpell` omit inherited entries even when
explicitly stored, so their result is not a complete compare-and-set fence.

The registered custom property may be visible to its owner, but must be
hidden from neighbors. Native underscore-prefixed properties are forbidden.
Each serialized property value is limited to 1 MiB. Spell arrays are sets
of at most 4096 unique, valid base SPEL form IDs; order does not matter.
Preserve unrelated abilities and other learned entries in the replacement.

A stale profile, runtime, life, property or learned set returns `false`
without changing either value. Invalid input throws before the commit.
`true` means the live state matches a queued snapshot, not that storage has
acknowledged it. Owner updates and spell-book changes are published after
the commit; transport failures are logged and do not change its result.

The same snapshot enables authoritative spell-list enforcement for this
character. Ordinary inherited spells also require explicit membership.
Inherited abilities and powers retain their normal rules. Equipment, cast
and spell-hit paths enforce membership independently of the legacy
`equipmentSpellCheckEnabled` setting. The policy persists across reloads.

## Runtime god mode

`mp.get(actorId, "isGodMode")` returns a boolean. The server gamemode may
set it with `mp.set(actorId, "isGodMode", true | false)` after applying its
own authorization policy. No client message sets this property.

While enabled, health decreases are refused before they are sent or applied,
including direct percentage writes and direct death calls. Healing still
works. Enabling the mode on a dead or respawning actor throws and does not
resurrect it. A new runtime actor identity revokes it, and it is not saved.

A valid damaging weapon or spell hit by a protected actor is lethal. The
normal hit ownership, range, equipment and timing checks still apply; zero
damage and healing do not become lethal. The gamemode's existing dying/death
policy still runs. Client flight, needs and visual behavior are separate
gamemode responsibilities.

`getNpcAIState()` also includes the NPC safety flags `isEssential`,
`isProtected` and `isUnique`, conservatively combining the authored base and
effective Base Data template. Unreadable inheritance throws. A script performing a broad NPC action must
check these together with profile, connection and server-ownership state.

## mp.makeEventSource()

Creates a new event source allowing you to catch specific game situations and pass them to a server as events. See [Events System](docs_events_system.md) for more information.

```typescript
/* Definition */
interface Mp {
  // ...
  makeEventSource(eventName: string, functionBody: string): void;
  // ...
}

/* Usage */
mp.makeEventSource("_onLocalDeath", `
    ctx.sp.on("update", () => {
      const pl = ctx.sp.Game.getPlayer();
      const isDead = pl.getActorValuePercentage("health") === 0;
      if (ctx.state.wasDead !== isDead) {
        if (isDead) {
          ctx.sendEvent();
        }
        ctx.state.wasDead = isDead;
      }
    });
  `);
);
mp._onLocalDeath = function(pcFormId) { /* ... */ };
```

## mp.get()

Returns the actual value of a specified property. If there is no value, then `undefined` returned.

```typescript
/* Definition */
interface Mp {
  // ...
  get(formId: number, propertyName: string): void;
  // ...
}

/* Usage */
mp.get(0xff000000, "type");
mp.get(0xff000000, "pos");
mp.get(0xff000000, "myAwesomeProperty");
```

## mp.set()

Changes value of the specified property.

```typescript
/* Definition */
interface Mp {
  // ...
  set(formId: number, propertyName: string, newValue: any): void;
  // ...
}

/* Usage */
mp.set(0xff000000, "pos", [0, 0, 0]);
```

## mp.loadNpcBatch()

Loads a bounded batch of existing placed NPC references without a connected
human. It does not place new actors, change the NPC inclusion policy, or run
AI. Saved changes are applied through the normal reference-loading path.

```typescript
loadNpcBatch(cursor: number, limit: number): {
  nextCursor: number;
  total: number;
  actorIds: number[];
};
```

Start at cursor `0`. The cursor counts load-order-winning ACHR placements in
ascending global-ID order, including candidates refused by the current policy
and the vanilla human reference. `actorIds` contains only successfully loaded
NPC identities; the human reference is excluded. Continue at `nextCursor`
until it equals `total`. Repeating a batch keeps loaded identities and their
current transforms. The index is rebuilt if a different ESPM loader is attached.

Both arguments must be integers. The limit is from 1 to 128; a cursor past
`total` is rejected, while a cursor equal to `total` returns an empty batch.
Recursive discovery of neighbouring chunks is suspended during the call, so
loading one NPC cannot trigger a whole cell load. Existing subscriptions still
update, and normal streaming resumes after the call.

Call `mp.prepareNpcLoad(): number` before accepting connections to build the
placement index without instantiating references. It returns candidate count.
Subsequent calls bound candidate count rather than
elapsed time: use small batches, yield between them, and measure the actual
load order. This method supplies loading infrastructure, not movement,
navigation, combat or unattended routines.

## NPC server authority and navigation

`mp.setNpcServerControlled(formId: number, controlled: boolean): void` marks
an existing NPC as server controlled and revokes its human host. Human actors
cannot acquire this flag. The flag persists in the save, stays private, and
prevents connected clients from submitting hosted movement or actions for it.
Observers receive its complete current movement snapshot when subscribing.

`mp.updateNpcMovement(formId: number, pos: number[], angle: number[], speed:
number): void` updates a server-controlled living, enabled NPC and streams the
standard movement message. Coordinates must be finite, speed must be 0 to 300,
and a single move cannot exceed 4096 units. The caller must supply navigation,
activity and combat rules; acquiring authority alone supplies none of them.

`mp.playNpcIdle(formId: number, animEventName: string): void` plays an
animation event on a living, enabled, server-controlled NPC that stands still
with its weapon away, in every game near it: an idle, or a furniture's enter
and exit (for example `IdleChairFrontEnter` and `IdleChairFrontExit`). A game
that loads the NPC later plays the last one at once. Stand the NPC at the
furniture's seat before the enter, and play the exit before moving it. The
name is 1 to 64 letters, digits or underscores.

`mp.getNavmeshRecords(cellOrWorldId: number): number[]` returns winning,
non-deleted NAVM identities belonging to that cell or world. Read each record's
NVNM field with `lookupEspmRecordById`. It does not supply pathfinding or alter
the older FindNavMeshes API.

## ESPM name provenance

`mp.lookupEspmRecordById(formId)` includes `isLocalized: boolean` when the
winning plugin's TES4 header is available. This is the localization flag
(`0x80`) on that file's header, including when the file overrides a form
from a different master. Individual record flags do not identify localized
strings. A missing header leaves the property absent; missing records still
return an empty lookup result.

In a localized plugin, a FULL field is a string-table ID, even when its bytes
happen to be printable. Use a decoded name or an editor-ID fallback rather
than interpreting those bytes as text. A proven unlocalized FULL can contain
short ordinary text of the same byte length.

## mp.clear()

Clears added properties and event sources.

```typescript
// Definition
clear(): void;
```

```typescript
// Usage
mp.clear();
```

## Rooms put back

`mp.putRoomsBack(cellOrWorldDescs)` puts every placed thing in these cells or
worlds that a script changed back to how the plugins place it, as the game
does when a cell resets. Its scripts start over (OnInit, then OnReset), a
lever, a pillar or a gate stands in its first pose, a door a script opened is
shut, and what a script switched on or off is as placed. Actors, what a
container holds, locks, and what the gamemode itself switched with
`isDisabled` are left as they are. It answers how many things were put back.
While somebody is near one of them it throws and changes nothing, so call it
for rooms nobody is in.

```typescript
mp.putRoomsBack(["161eb:Skyrim.esm", "371de:Skyrim.esm"]);
```

`mp.putRoomsBack(cellOrWorldDescs, questDescs)` puts these quests back with
them, for a dungeon whose own quest its things ask (Yngol Barrow's helmet
opens the way out only while its quest has not reached stage 50). Each is as if
it had never run: stopped, with no stage done. A key or a book it created goes
if it is still in those rooms, and stays with a person who carries it. One that
starts with the game starts again.

```typescript
mp.putRoomsBack(["151f5:Skyrim.esm"], ["434a3:Skyrim.esm"]);
```

## Names a game is told

`mp.setNamesKnownOnly(on)` decides whose names each game is told. Off is
upstream: every game that streams a character in is told their real name.
On, a character's name reaches only the games of people who know them, and
every other game is told `Stranger`: in the name over their head, the name the
crosshair and console read, and every appearance message sent about them. An
actor with no profile (an NPC, a creature) keeps its name. Turn it on as the
gamemode loads, before anybody joins.

`mp.setKnownNames(listenerFormId, knownFormIds)` replaces the whole set of
actors whose real names the listener's game is told, at most 1000. The
listener always knows itself. A game that already has one of the people whose
name it may now see, or may no longer see, streamed in is sent their
appearance again with that name, and the name over their head changes where
they stand. Do not resend the appearance from the gamemode to make it happen.

## Clothes a faction's members cast in

On a Thornswood server an ordinary hand spell needs a worn robe: body clothing
whose record is named a robe.

`mp.setMemberRobes(formIds)` replaces the whole list of garments only a
faction's members may cast in. They stop being a robe for everybody else, also
the ones whose record is named a robe.

`mp.setOwnRobes(actorFormId, formIds)` replaces the ones that are a robe for
one character. The server checks each cast and hit by it, and the character's
own game is told at once, so it starts the cast. It is not saved: say it again
when the character comes in after a restart.
