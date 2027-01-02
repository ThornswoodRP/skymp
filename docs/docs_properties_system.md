# Properties System

This page contains common information about the property system of the API.

## Built-in Properties List

Some of the properties are built-in. It means that they are defined by the skymp server itself, not by scripts. You are able to use `mp.get`/`mp.set` with built-in properties just like with properties added by your code.

### Modifiable properties

These properties can be modified by a script with `mp.set`.

- pos (`[0,0,0]`)
- angle (`[0,0,0]`)
- worldOrCellDesc (`"3c:Skyrim.esm"`)
- inventory
- goodsShown (goods a container shows to one actor besides what it holds, `{ actor, entries }` with entries as in inventory; set in `onActivate`, sent to that actor as the container opens, in no save, and gone when they close it or leave; a take of one asks `onTakeItem`, whose seventh argument is then `true`, and goes into their pack)
  - For a box whose register handles both sides of a transfer, set `{ actor, entries, registerOnly: true }` in `onActivate`. This opening shows only those entries. An empty list still accepts deposit requests. A put or take sends the server event `onGoodsMove(boxId, actorId, take, entry)`. The actor must have the box open and the item must be in the pack or private view. The register must check the person's rights and the current count, then commit the transfer itself. No handler response moves items automatically. Closing or leaving clears the view.
- appearance
- isOpen
- isDisabled
- isLocked (whether a door's or a container's lock is shut, kept and saved by the server for everybody; setting it shuts or opens the lock, as Papyrus `Lock` does)
- lockLatch (a latch on one half of a load door: a press on it goes through while the lock is shut and leaves the lock shut, so a lock keeps people out without shutting them in; kept and saved by the server; a door that does not teleport takes none)

### Readonly properties

These properties can NOT be modified by a script with `mp.set`.

- isDeleted (whether a script deleted the reference; it is off the grid, and in memory until `mp.destroyActor`)
- type (`"MpActor"/"MpObjectReference"`)
- baseDesc (`"12eb7:Skyrim.esm"`)
- formDesc (`"0"`, `"1"`, `"14:Skyrim.esm"`)
- equipment
- isOnline
- neighbors ([0xff000000, 0xff000001, ...])
