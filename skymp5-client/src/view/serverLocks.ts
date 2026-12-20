import { ObjectReference } from "skyrimPlatform";

/*
  THORNSWOOD (Thornswood #9062). What the server keeps of each lock, by this
  game's id for the reference, with the server's id beside it, since this
  game uses a local id again for another reference.

  true or false: the lock the server keeps (MpObjectReference::IsLocked),
  told by its CreateActor or by an isLocked update
  (ModelApplyUtils.applyModelIsLocked). null: the server keeps no lock here.
  A reference the server holds as the plugins
  place it is not sent at all (PartOne, IsAsThePluginsPlaceIt), and its lock
  on the server is the plugins' own, the lock this game loaded it with: a
  placed reference that loads locked with nothing told of it is noted as
  locked (notePlaced).

  ActivationService reads it: a lock the server keeps shut that opens here
  is told to the server.

  A latch (lockLatch, MpObjectReference::HasLockLatch): this half of a load
  door opens from its side while the lock is shut and leaves it shut, so a
  house locked from the street is left from inside. The game keeps one lock
  for both halves, so the half stays locked here; its activation stays
  blocked (ObjectReferenceEx.dealWithRef), which keeps Skyrim's lockpicking
  away from it, and ActivationService sends its press to the server.
*/
export class ServerLocks {
  private static entries = new Map<number, { remoteId: number; lock: boolean | null }>();
  private static latches = new Map<number, number>();

  static set(localId: number, remoteId: number, lock: boolean | null): void {
    ServerLocks.entries.set(localId, { remoteId, lock });
  }

  // A plugin reference as its cell loads (ObjectReferenceEx.dealWithPlacedRefs).
  static notePlaced(refr: ObjectReference): void {
    const id = refr.getFormID();
    const entry = ServerLocks.entries.get(id);
    if (entry && entry.remoteId === id) {
      return; // the server said
    }
    if (refr.isLocked()) {
      ServerLocks.entries.set(id, { remoteId: id, lock: true });
    } else {
      ServerLocks.entries.delete(id);
    }
  }

  static setLatch(localId: number, remoteId: number, latch: boolean): void {
    if (latch) {
      ServerLocks.latches.set(localId, remoteId);
    } else {
      ServerLocks.latches.delete(localId);
    }
  }

  // Whether the server latched this half; without remoteId, by this game's id alone.
  static latched(localId: number, remoteId?: number): boolean {
    const was = ServerLocks.latches.get(localId);
    return was !== undefined && (remoteId === undefined || was === remoteId);
  }

  // undefined: nothing known of it, or the local id now names another one.
  static get(localId: number, remoteId: number): boolean | null | undefined {
    const entry = ServerLocks.entries.get(localId);
    return entry && entry.remoteId === remoteId ? entry.lock : undefined;
  }
}
