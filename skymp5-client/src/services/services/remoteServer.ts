// @ts-expect-error (TODO: Remove in 2.10.0)
import { Actor, Form, FormType, Menu, interruptCast, castSpellImmediate, printConsole, applyAnimationVariablesToActor, ActorAnimationVariables } from 'skyrimPlatform';
import {
  Ammo,
  Armor,
  Cell,
  Game,
  ObjectReference,
  PlayerPositionEventType,
  TESModPlatform,
  Ui,
  Utility,
  WorldSpace,
  Weapon,
  on, // TODO: use this.controller.on instead
  once, // TODO: use this.controller.once instead
  storage, // TODO: use this.sp.storage instead
} from 'skyrimPlatform';

import * as messages from '../../messages';

/* eslint-disable @typescript-eslint/no-empty-function */
import { ObjectReferenceEx } from '../../extensions/objectReferenceEx';
import { IdManager } from '../../lib/idManager';
import { nameof } from '../../lib/nameof';
import { setActorValuePercentage } from '../../sync/actorvalues';
import { applyAppearanceToPlayer } from '../../sync/appearance';
import { endsOnFootstep, isBedTransition } from '../../sync/animation';
import { isBadMenuShown, syncSpellEquipment, SpellType } from '../../sync/equipment';
import { Inventory, acceptPreloadedInventoryBase, applyInventory, getDiff, getInventory, inventoryEntriesEqual, resetInventoryBase } from '../../sync/inventory';
import { Movement, Transform } from '../../sync/movement';
import { learnSpells, removeAllSpells } from '../../sync/spell';
import { markEnchantmentsKnown } from '../../sync/enchantments';
import { DestructionModel, ModelApplyUtils } from '../../view/modelApplyUtils';
import { FormModel, WorldModel } from '../../view/model';
import { LoadGameService } from './loadGameService';
import { UpdateMovementMessage } from '../messages/updateMovementMessage';
import { ChangeValuesMessage } from '../messages/changeValuesMessage';
import { KillMoveMessage } from '../messages/killMoveMessage';
import { UpdateAnimationMessage } from '../messages/updateAnimationMessage';
import { UpdateEquipmentMessage } from '../messages/updateEquipmentMessage';
import { RagdollService } from './ragdollService';
import { WorldCleanerService } from './worldCleanerService';
import { UpdateAppearanceMessage } from '../messages/updateAppearanceMessage';
import { TeleportMessage } from '../messages/teleportMessage';
import { DeathStateContainerMessage } from '../messages/deathStateContainerMessage';
import { RespawnNeededError } from '../../lib/errors';
import { OpenContainerMessage } from '../messages/openContainerMessage';
import { ActivateMessage } from '../messages/activateMessage';
import { ClientListener, CombinedController, Sp } from './clientListener';
import { HostStartMessage } from '../messages/hostStartMessage';
import { HostStopMessage } from '../messages/hostStopMessage';
import { ConnectionMessage } from '../events/connectionMessage';
import { SetInventoryMessage } from '../messages/setInventoryMessage';
import { CreateActorMessage, CreateActorMessageAdditionalProps } from '../messages/createActorMessage';
import { DestroyActorMessage } from '../messages/destroyActorMessage';
import { SetRaceMenuOpenMessage } from '../messages/setRaceMenuOpenMessage';
import { UpdatePropertyMessage } from '../messages/updatePropertyMessage';
import { TeleportMessage2 } from '../messages/teleportMessage2';

// TODO: refactor worldViewMisc into service
import {
  getObjectReference,
  getViewFromStorage,
  remoteIdToLocalId,
  serverIdToLocalId,
} from '../../view/worldViewMisc';
import { TimeService } from './timeService';
import { logTrace, logError } from '../../logging';

import { SpellCastMessage } from '../messages/spellCastMessage';
import { UpdateAnimVariablesMessage } from '../messages/updateAnimVariablesMessage';
import { MsgType } from '../../messages';

const carriedOutTeleportSeqKey = 'thornswoodCarriedOutTeleportSeq';

interface TeleportArrival {
  worldOrCell: number;
  pos: number[];
  since: number;
  changing: boolean;
}

export const getPcInventory = (): Inventory | undefined => {
  const res = storage['pcInv'];
  if (typeof res === 'object' && (res as any)['entries']) {
    return res as Inventory;
  }
  return undefined;
};

// THORNSWOOD PATCH (Thornswood #7628): one pack entry as the outfit check's
// records name it, by its form and count and where it is worn, never by a
// name somebody typed.
const outfitEntry = (entry: Inventory['entries'][0]) => ({
  baseId: entry.baseId, count: entry.count, worn: !!entry.worn, wornLeft: !!entry.wornLeft,
});

const setPcInventory = (inv: Inventory): void => {
  storage['pcInv'] = inv;
};

/*
  THORNSWOOD PATCH (Thornswood #2146). The server's pack is applied every five
  seconds until the game holds it, and a difference that an apply did not
  close is written to the log, entry by entry.

  This used to stop applying a difference that came back three times in a
  row (22 September, the boots: "notifications of looting boots keeps popping
  up"), which hid the difference instead of closing it. What kept it open was
  found and fixed in sync/inventory.ts: a tempered piece's health compared as
  two spellings of one number (healthOf), and a piece taken away by a list
  the game did not hold (takeAway). So every pass applies again, the way any
  other difference is applied.

  Nothing is applied while the game is paused, because TESModPlatform.addItemEx
  and removeInventoryItems refuse all work then: a pass there would change
  nothing and be logged as a difference that did not close.

  Each difference that is still there five seconds after it was applied is
  written once to skyrim-platform.log (printConsole goes there), the entries
  in full, so the next cause is a log line and not a guess. The apply goes on
  regardless.
*/
let pcInvLastApply = 0;
let pcInvAppliedSig = '';
let pcInvReportedSig = '';

on('update', () => {
  if (storage['ownerInventorySettling'] === true) { return; }
  if (isBadMenuShown() || Ui.isMenuOpen('RaceSex Menu')) {
    return;
  }
  if (Date.now() - pcInvLastApply <= 5000) {
    return;
  }
  if (Utility.isInMenuMode()) {
    return;
  }
  pcInvLastApply = Date.now();

  const pcInv = getPcInventory();
  if (!pcInv) {
    return;
  }
  const pl = Game.getPlayer();
  if (!pl) {
    return;
  }

  // ignoreWorn true, to match the apply below: what is equipped is the
  // equipment sync's business and not this one's.
  const diff = getDiff(pcInv, getInventory(pl), true, true).entries;
  if (diff.length === 0) {
    pcInvAppliedSig = '';
    pcInvReportedSig = '';
    return;
  }

  const sig = JSON.stringify(diff);
  if (sig === pcInvAppliedSig && sig !== pcInvReportedSig) {
    pcInvReportedSig = sig;
    printConsole(
      `[thornswood] inventory: this difference was applied five seconds ago ` +
      `and is still there, applying it again: ${sig}`
    );
  }
  pcInvAppliedSig = sig;

  applyInventory(pl, pcInv, false, true);
});

const unequipIronHelmet = () => {
  const ironHelment = Armor.from(Game.getFormEx(0x00012e4d));
  const pl = Game.getPlayer();
  if (pl) {
    pl.unequipItem(ironHelment, false, true);
  }
};

// What onUpdatePropertyMessage puts on a placed reference itself. Any other
// property goes on the reference's form in the world model.
const placedReferenceProps = new Set(['inventory', 'isOpen', 'destruction', 'isLocked',
  'lockLatch', 'lockLevel', 'isHarvested', 'disabled', 'isDisabled']);

interface PlacedFlags {
  idx: number;
  harvested: boolean;
  disabled: boolean;
  loading: boolean;
  hasUpdate?: boolean;
}

type MountApi = {
  getCurrentMount?(actorId: number): number | null;
  setMountedStorm?(horseId: number, penalty: number): void;
};

export class RemoteServer extends ClientListener {
  constructor(private sp: Sp & MountApi, private controller: CombinedController) {
    super();

    this.controller.on("update", () => this.reconcileMounts());
    this.controller.on("positionPlayer", e => this.onPlayerPosition(e.eventType));
    this.controller.emitter.on("hostStartMessage", (e) => this.onHostStartMessage(e));
    this.controller.emitter.on("hostStopMessage", (e) => this.onHostStopMessage(e));
    this.controller.emitter.on("setInventoryMessage", (e) => this.onSetInventoryMessage(e));
    this.controller.emitter.on("openContainerMessage", (e) => this.onOpenContainerMessage(e));
    this.controller.emitter.on("updateMovementMessage", (e) => this.onUpdateMovementMessage(e));
    this.controller.emitter.on("updateAnimationMessage", (e) => this.onUpdateAnimationMessage(e));
    this.controller.emitter.on("updateEquipmentMessage", (e) => this.onUpdateEquipmentMessage(e));
    this.controller.emitter.on("changeValuesMessage", (e) => this.onChangeValuesMessage(e));
    this.controller.emitter.on("updateAppearanceMessage", (e) => this.onUpdateAppearanceMessage(e));
    this.controller.emitter.on("teleportMessage", (e) => this.onTeleportMessage(e));
    this.controller.emitter.on("teleportMessage2", (e) => this.onTeleportMessage(e));
    this.controller.emitter.on("createActorMessage", (e) => this.onCreateActorMessage(e));
    this.controller.emitter.on("destroyActorMessage", (e) => this.onDestroyActorMessage(e));
    this.controller.emitter.on("setRaceMenuOpenMessage", (e) => this.onSetRaceMenuOpenMessage(e));
    this.controller.emitter.on("updatePropertyMessage", (e) => this.onUpdatePropertyMessage(e));
    this.controller.emitter.on("killMoveMessage", (e) => this.onKillMoveMessage(e));
    this.controller.emitter.on("deathStateContainerMessage", (e) => this.onDeathStateContainerMessage(e));

    this.controller.emitter.on("connectionAccepted", () => this.handleConnectionAccepted());
    this.controller.emitter.on("connectionDisconnect", () => this.handleConnectionAccepted());
    this.controller.emitter.on("connectionFailed", () => this.handleConnectionAccepted());
    this.controller.emitter.on("connectionDenied", () => this.handleConnectionAccepted());

    this.controller.emitter.on("spellCastMessage", (e) => this.onSpellCastMessage(e));
    this.controller.emitter.on("updateAnimVariablesMessage", (e) => this.onUpdateAnimVariablesMessage(e));

    // THORNSWOOD PATCH (Thornswood #6253). The server no longer announces a
    // plugin reference nothing has changed, so the ones it holds are dealt
    // with here as their cell loads. See ObjectReferenceEx.dealWithPlacedRefs.
    this.controller.on("cellFullyLoaded", (e) => {
      if (e.cell) {
        ObjectReferenceEx.dealWithPlacedRefs(e.cell);
      }
    });

  }

  private onHostStartMessage(event: ConnectionMessage<HostStartMessage>) {
    const msg = event.message;
    const target = msg.target;

    let hosted = storage['hosted'];
    if (typeof hosted !== typeof []) {
      // if you try to switch to Set please checkout .concat usage.
      // concat compiles but doesn't work as expected
      hosted = new Array<number>();
      storage['hosted'] = hosted;
    }

    if (!(hosted as Array<unknown>).includes(target)) {
      (hosted as Array<unknown>).push(target);
    }
  }

  private onHostStopMessage(event: ConnectionMessage<HostStopMessage>) {
    const msg = event.message;
    const target = msg.target;
    logTrace(this, 'hostStop ' + target.toString(16));

    const hosted = storage['hosted'] as Array<number>;
    if (typeof hosted === typeof []) {
      storage['hosted'] = hosted.filter((x) => x !== target);
    }
  }

  private onSetInventoryMessage(event: ConnectionMessage<SetInventoryMessage>): void {
    this.numSetInventory++;

    const msg = event.message;
    this.ownerInventory = msg.inventory;
    const epoch = this.ownerSpawnEpoch;
    once('update', () => {
      if (epoch !== this.ownerSpawnEpoch) { return; }
      setPcInventory(msg.inventory);
      this.recordOwnerOutfit('inventory-received');

      let blocked = false;

      this.controller.emitter.emit('queryBlockSetInventoryEvent', {
        block: () => blocked = true
      });

      if (!blocked) {
        pcInvLastApply = 0;
      }
    });
  }

  // A mount is authorized by the server for a particular rider and horse.
  // Each client resolves both references in the current frame and uses the
  // engine's real relation, never a last-ridden-horse guess.
  readonly currentMountForView = (localId: number): number => {
    const read = this.sp.getCurrentMount;
    return typeof read === 'function' ? Number(read(localId)) || 0 : 0;
  };
  // THORNSWOOD (Thornswood #10234). The horse the server says this character
  // rides, by its id there. This game moves that horse and says where it is
  // (SendInputsService), so nothing else here may move it (FormView).
  readonly getRiddenHorse = (): number => {
    const own = this.worldModel.forms[this.worldModel.playerCharacterFormIdx];
    const horse = own?.thornswoodMount || 0;
    return horse === this.departingHorse ? 0 : horse;
  };
  private lastMountHeartbeat = -Infinity;
  private departingHorse = 0;
  private mountAttempts = new Map<number, { horse: number; riderLocal: number; horseLocal: number; at: number }>();
  private mountedLocals = new Map<number, number>();
  private reconcileMounts(): void {
    // A local clock correction must not hold a dismounted horse in a storm.
    const clock = (globalThis as { performance?: { now?: () => number } }).performance;
    const now = clock?.now?.() ?? Date.now();
    if (now >= this.lastMountHeartbeat && now - this.lastMountHeartbeat < 500) return;
    this.lastMountHeartbeat = now;
    const currentMount = this.sp.getCurrentMount;
    const own = this.getMyRemoteRefrId();
    if (!own || typeof currentMount !== 'function') {
      this.mountAttempts.clear();
      this.mountedLocals.clear();
      this.sp.setMountedStorm?.(0, 0);
      return;
    }
    // #8843. The native task checks the horse again before applying a delta.
    // Repeat the desired state so a missed attachment can recover next tick.
    let stormHorse = 0, stormPenalty = 0;
    const alive = new Set<number>();
    for (const form of this.worldModel.forms) {
      if (!form?.refrId) continue;
      const remoteId = form.refrId;
      const mine = remoteId === own;
      // #11207. Keep the old lease from seating the player again while
      // the camera hands off. A zero heartbeat releases it on the server.
      const moving = mine && this.teleportsOnTheirWay.has(0x14);
      if (moving && form.thornswoodMount) this.departingHorse = form.thornswoodMount;
      const leaving = moving || (mine && !!this.departingHorse && this.departingHorse === form.thornswoodMount);
      const desired = leaving ? 0 : form.thornswoodMount || 0;
      const knownMount = this.mountedLocals.has(remoteId) || this.mountAttempts.has(remoteId);
      // Also inspect the owner when no lease exists: an unauthorized local
      // mount (for example an unmanaged horse) must be dismounted.
      if (!mine && form.thornswoodMount === undefined && !knownMount) continue;
      if (!desired && !knownMount && !mine) continue;
      alive.add(remoteId);
      const localId = mine ? 0x14 : remoteIdToLocalId(remoteId);
      const rider = localId ? Actor.from(Game.getFormEx(localId)) : null;
      if (!rider || !rider.is3DLoaded()) continue;
      const localHorse = desired ? remoteIdToLocalId(desired) : 0;
      // Reapply the relationship after the rider or horse is streamed in
      // with a new local reference. The own rider is allowed to dismount.
      const attempt = this.mountAttempts.get(remoteId);
      if (attempt && (attempt.horse !== desired || attempt.riderLocal !== localId || attempt.horseLocal !== localHorse)) {
        this.mountAttempts.delete(remoteId);
        this.mountedLocals.delete(remoteId);
      }
      const actual = Number(currentMount(localId)) || 0;
      if (!mine && !actual) {
        // An observer's clone can unload and respawn without changing the
        // desired remote horse. Permit another local attach after it has
        // disappeared, or when an earlier engine request did not complete.
        this.mountedLocals.delete(remoteId);
        const pending = this.mountAttempts.get(remoteId);
        if (pending && (now < pending.at || now - pending.at >= 1500)) this.mountAttempts.delete(remoteId);
      }
      if (actual && (!desired || (localHorse && actual !== localHorse))) {
        this.controller.lookupListener(WorldCleanerService).mountBusy(localId, true);
      } else if (desired && localHorse && !actual && !this.mountAttempts.has(remoteId) && !this.mountedLocals.has(remoteId)) {
        const horse = Actor.from(Game.getFormEx(localHorse));
        if (horse && horse.is3DLoaded()) {
          this.mountAttempts.set(remoteId, { horse: desired, riderLocal: localId, horseLocal: localHorse, at: now });
          horse.activate(rider, true);
        }
      }
      if (desired && actual && actual === localHorse) {
        this.mountedLocals.set(remoteId, actual);
        if (mine) {
          const penalty = form.thornswoodNeeds?.mountStorm;
          if (typeof penalty === 'number' && Number.isFinite(penalty) && penalty > 0 && penalty < 100 &&
              this.sp.mpClientPlugin.isConnected()) {
            stormHorse = actual;
            stormPenalty = penalty;
          }
        }
      }
      if (!desired) {
        this.mountAttempts.delete(remoteId);
        this.mountedLocals.delete(remoteId);
      }
      if (mine && (leaving || desired || actual || knownMount || this.mountAttempts.has(remoteId))) {
        this.controller.emitter.emit("sendMessage", {
          message: { t: messages.MsgType.CustomPacket, contentJsonDump: JSON.stringify({
            customPacketType: "mountState", horseId: desired && actual === localHorse && actual
              ? desired % 0x100000000 : 0
          }) }, reliability: "reliable"
        });
      }
    }
    this.sp.setMountedStorm?.(stormHorse, stormPenalty);
    this.mountAttempts.forEach((_, remoteId) => { if (!alive.has(remoteId)) this.mountAttempts.delete(remoteId); });
    this.mountedLocals.forEach((_, remoteId) => { if (!alive.has(remoteId)) this.mountedLocals.delete(remoteId); });
  }

  private onOpenContainerMessage(event: ConnectionMessage<OpenContainerMessage>): void {
    const epoch = this.ownerSpawnEpoch;
    once('update', async () => {
      await Utility.wait(0.1); // Give a chance to update inventory
      if (epoch !== this.ownerSpawnEpoch) { return; }

      const remoteId = event.message.target;
      const localId = remoteIdToLocalId(remoteId);
      let refr = ObjectReference.from(Game.getFormEx(localId));

      if (refr === null) {
        logError(this, 'onOpenContainerMessage - refr not found', 'remoteId', remoteId.toString(16), 'localId', localId.toString(16));
        return;
      }

      // THORNSWOOD PATCH (Thornswood #3159). See packBeforeBench.
      if (refr.getBaseObject()?.getType() === FormType.Furniture) {
        await this.packBeforeBench();
        if (epoch !== this.ownerSpawnEpoch) { return; }
        // SP3 wrappers expire on Papyrus updates. Keep the id across the
        // inventory wait, then resolve again in the current update.
        refr = ObjectReference.from(Game.getFormEx(remoteIdToLocalId(remoteId)));
        if (refr === null) {
          logError(this, 'onOpenContainerMessage - furniture left while waiting for inventory', 'remoteId', remoteId.toString(16));
          return;
        }
      }

      /*
        THORNSWOOD (Thornswood #6622). Pickpocketing is between people only.
        The server opens another person's pack to a sneaking person who
        pressed them, with the pack sent just before (MpObjectReference,
        ProcessActivateNormal). This game never puts somebody else's pack on
        their character (FormView applies a pack only to what is not an
        actor), so it is put there now, and the press below is the game's
        own: a sneaking press on a character opens the steal window over
        that pack, and the game rolls each take. A take comes back as a
        TakeItem from that person (ContainersService).
      */
      const npcMark = refr.getBaseObject()?.getType() === FormType.NPC ? Actor.from(refr) : null;
      if (npcMark) {
        const markModel = this.worldModel.forms.find((f) => f?.refrId === remoteId);
        if (!markModel?.inventory) {
          logError(this, 'onOpenContainerMessage - no pack for the person', 'remoteId', remoteId.toString(16));
          return;
        }
        ModelApplyUtils.applyModelInventory(npcMark, markModel.inventory);
      }

      /*
        THORNSWOOD (Thornswood #9546). The server also opens a downed
        person's pack to anybody who pressed them, sneaking or not, and says
        so with plainPack. A downed person is not robbed, and a press that is
        not a sneak would start a conversation rather than open a pack, so
        the pack opens the way a companion's does, with no steal roll. A take
        still comes back as a TakeItem from that person, which the server
        holds to the same rules (MpActor::MayOpenPack).
      */
      if (npcMark && event.message.plainPack === true) {
        npcMark.openInventory(true);
      } else {
        refr.activate(Game.getPlayer(), true);
      }

      const baseObject = refr.getBaseObject();
      const baseType = baseObject?.getType();

      let functionChecker: (() => boolean) | null = null;
      let factName = "";
      let delaySeconds = -1.0;
      if (baseType === FormType.Container || baseType === FormType.NPC) {
        // A person's pack in the steal window is the same menu (#6622).
        functionChecker = () => Ui.isMenuOpen("ContainerMenu");
        factName = "'ContainerMenu open'";
        delaySeconds = 0.0;
      } else if (baseType === FormType.Furniture) {
        functionChecker = () => !!Game.getPlayer()?.getFurnitureReference();
        factName = "'getFurnitureReference not null'";
        delaySeconds = 1.0;
      }

      if (functionChecker === null) {
        logTrace(this, "onOpenContainerMesage - not a container or furniture", baseType);
        return;
      }

      // In SkyMP containers have 2-nd, closing activation under the hood.
      // This differs from Skyrim's behavior, where it's just one activation.

      (async () => {
        logTrace(this, "onOpenContainerMesage - waiting for", factName, "to be true");
        while (!functionChecker()) await Utility.wait(0.1);

        logTrace(this, "onOpenContainerMesage - waiting for", factName, "to be false");
        while (functionChecker()) await Utility.wait(0.1);

        logTrace(this, "onOpenContainerMesage - menu closed", factName);

        const message: ActivateMessage = {
          t: messages.MsgType.Activate,
          data: {
            caster: 0x14, target: event.message.target, isSecondActivation: true
          }
        };

        logTrace(this, "onOpenContainerMesage - waiting", delaySeconds, "seconds before sending ActivateMessage");

        Utility.waitMenuMode(delaySeconds).then(() => {
          this.controller.emitter.emit("sendMessage", {
            message: message,
            reliability: "reliable"
          });

          logTrace(this, "onOpenContainerMesage - sent ActivateMessage", message);
        });
      })();
    });
  }

  /*
    THORNSWOOD PATCH (Thornswood #3159). A bench opens on the pack the server
    sent last, put into the game first.

    The game's crafting menu lists what it can make from the pack as it opens,
    and this client applies no inventory while that menu is open
    (isBadMenuShown). A bench that draws from chests is sent the pack with
    the chests' materials in it just before it is opened (the server's
    MpActor::OpenBenchStock), and the only thing between that and the menu was
    the tenth of a second above, which does not wait for anything: the apply
    goes through the game's inventory queue over later frames. So here the
    queue is let finish what it already holds, the server's pack is applied if
    the game's still differs from it, and the bench opens once the queue has
    done that too (getInventoryQueueFence says when work queued before it has
    run). Waiting for the queue first is what keeps an apply already on its
    way from being counted twice, as the owner's spawn does
    (ownerInventoryPending).

    Nothing is applied when the periodic apply would not apply either: while
    the owner's inventory is settling at a spawn, while a menu is open, or with
    no pack from the server yet. The bench then opens as it always did.
  */
  private async packBeforeBench(): Promise<void> {
    if (!Game.getPlayer() || !getPcInventory() || storage['ownerInventorySettling'] === true || isBadMenuShown() || Utility.isInMenuMode()) {
      return;
    }
    const epoch = this.ownerSpawnEpoch;
    await this.inventoryQueueRan();
    if (epoch !== this.ownerSpawnEpoch || storage['ownerInventorySettling'] === true || isBadMenuShown() || Utility.isInMenuMode()) {
      return;
    }
    // A native player wrapper cannot cross that await. The server may have
    // sent a newer pack while the queue drained, so read both again.
    const pc = Game.getPlayer();
    const inv = getPcInventory();
    if (!pc || !inv) { return; }
    if (getDiff(inv, getInventory(pc), true, true).entries.length === 0) {
      return;
    }
    // The periodic apply waits its five seconds from this one.
    pcInvLastApply = Date.now();
    applyInventory(pc, inv, false, true);
    await this.inventoryQueueRan();
  }

  /*
    THORNSWOOD PATCH (Thornswood #6723). An owner spawn that gives up ends
    the pack hold, as one that settles does.

    ownerInventorySettling holds back the 5 second pack apply, the bench's
    apply and the game's equipment sends while the owner's pack and outfit
    are rebuilt at a spawn, so none of them works on a half built pack. A
    spawn that gave up (the outfit check out of tries, the arrival never
    made, the creation pack never taken) used to leave the hold set for the
    rest of the session, on the reading that a reconnect brings a fresh
    snapshot. Nothing reconnects, though: the session goes on, and every
    pack the server sends after that stays out of the game. That is #6723,
    measured on Main on 24 Nov (Thornswood-Ops issues/6723.md): the giver's
    check failed, the server took the traded ebony set and half the potions
    out of the pack, and the giver's game kept wearing the set the receiver
    now held (the "duplicate") and never showed the potions given back (the
    "vanished" remainder). The held equipment sends kept the record stale
    as well, so the next login failed the same way (#6717).

    So a spawn that gives up records why, lets the game's inventory queue
    finish what it already holds (the same fence that orders a settling
    spawn), and then ends the hold. The face menu stays closed, which is
    what a failed check says. While a creation is under way the face menu's
    own wait owns the hold, as it does after a settled spawn.
  */
  private async endFailedOwnerSpawn(stage: string, isCurrent: () => boolean): Promise<void> {
    this.finishOwnerSpawn?.(false);
    this.recordOwnerOutfit(stage);
    await this.inventoryQueueRan();
    if (!isCurrent() || this.raceMenuRequested) { return; }
    this.releaseOwnerInventory();
  }

  private releaseOwnerInventory(): void {
    this.ownerUseSpawnEquipment = false;
    delete storage['ownerInventorySettling'];
  }

  // Thornswood #11282. Returning to the world by a move has no native
  // loading screen. A missing or older page cannot hold up a spawn.
  private notifyOwnerScreen(stage: 'spawning' | 'arrived' | 'failed'): void {
    try {
      this.sp.browser?.executeJavaScript(
        `if (window.thornswoodLoadscreen && typeof window.thornswoodLoadscreen.${stage} === 'function') window.thornswoodLoadscreen.${stage}();`);
    } catch (e) { logError(this, 'Could not notify the loading screen', e); }
  }

  private async inventoryQueueRan(): Promise<void> {
    const ran = this.sp.getInventoryQueueFence();
    while (!ran()) {
      await Utility.wait(0.05);
    }
  }

  private onTeleportMessage(event: ConnectionMessage<TeleportMessage> | ConnectionMessage<TeleportMessage2>): void {
    const msg = event.message;
    const epoch = this.ownerSpawnEpoch;
    const owner = this.getMyActorIndex();
    const id = "idx" in msg ? this.getIdManager().getId(msg.idx) : owner;
    // A missing actor and an unattached player both have index -1.
    if (id < 0) return;
    const isMyCharacter = id === owner;
    // A hosted NPC can lose both its slot and its local reference while
    // Skyrim is removing the old actor's ragdoll. Check both on return.
    const form = isMyCharacter ? undefined : this.worldModel.forms[id];
    const sameForm = () => form && this.worldModel.forms[id] === form &&
      "idx" in msg && this.getIdManager().getId(msg.idx) === id;

    // #1932. The old client started 233 latent ragdoll removals and moves
    // for a single door. Keep one move per reference and its newest order.
    const queueMove = (key: number) => {
      logTrace(this, "Teleporting id", id, "refrId", key.toString(16), "...", msg.pos,
        "cell/world is", msg.worldOrCell.toString(16));
      const pending = this.teleportsOnTheirWay.get(key);
      if (isMyCharacter) {
        const last = pending?.msg.teleportSeq;
        if (msg.teleportSeq === undefined ? last !== undefined :
            msg.teleportSeq <= Math.max(last ?? 0, this.getCarriedOutTeleportSeq())) return;
        const horse = this.worldModel.forms[id]?.thornswoodMount;
        if (horse) this.departingHorse = horse;
      }
      this.teleportsOnTheirWay.set(key, { msg, form });
      if (pending && pending.form === form) return;

      // #11207. Whiterun's gate orders the rider out while Skyrim can
      // still be using the horse's camera. Wait before starting cleanup
      // and recheck at its completion. Only MoveTo consumes the order.
      let cleaned = false;
      const advance = () => {
        if (epoch !== this.ownerSpawnEpoch) return;
        const newest = this.teleportsOnTheirWay.get(key);
        if (!newest || newest.form !== form) return;
        const m = newest.msg;
        if (isMyCharacter && typeof m.teleportSeq === "number" &&
            m.teleportSeq <= this.getCarriedOutTeleportSeq()) {
          this.teleportsOnTheirWay.delete(key);
          return;
        }
        const current = isMyCharacter ? Game.getPlayer() : sameForm() ? getObjectReference(id) : null;
        if (isMyCharacter && (!current || this.controller.lookupListener(WorldCleanerService).mountBusy(key, true))) {
          once('update', advance);
          return;
        }
        if (!current || current.getFormID() !== key) {
          this.teleportsOnTheirWay.delete(key);
          return;
        }
        const actor = Actor.from(current);
        if (actor && !cleaned) {
          cleaned = true;
          this.controller.lookupListener(RagdollService).safeRemoveRagdollFromWorld(actor, advance);
          return;
        }
        this.teleportsOnTheirWay.delete(key);
        TESModPlatform.moveRefrToPosition(
          current,
          Cell.from(Game.getFormEx(m.worldOrCell)),
          WorldSpace.from(Game.getFormEx(m.worldOrCell)),
          m.pos[0],
          m.pos[1],
          m.pos[2],
          m.rot[0],
          m.rot[1],
          m.rot[2],
        );
        // #8752. MoveTo returns before Skyrim even begins changing cells.
        // Keep the newest order across script reloads, but do not tell the
        // server we arrived using a sample from the world we just left.
        if (isMyCharacter && typeof m.teleportSeq === "number") {
          storage[carriedOutTeleportSeqKey] = m.teleportSeq;
          storage['thornswoodTeleportArrival'] = {
            worldOrCell: m.worldOrCell, pos: m.pos, since: Date.now(), changing: false,
          };
        }
      };
      if (isMyCharacter) once('update', advance);
      else advance();
    };

    // An earlier callback may already be first in the next update. Record a
    // new owner order now. All native lookups and moves still run on update.
    if (isMyCharacter) queueMove(0x14);
    else once('update', () => {
      if (epoch !== this.ownerSpawnEpoch || !sameForm()) return;
      const localId = getObjectReference(id)?.getFormID();
      if (localId && localId !== 0x14) queueMove(localId);
    });
  }

  private onCreateActorMessage(event: ConnectionMessage<CreateActorMessage>): void {
    const msg = event.message;
    // #11252. A new visit replaces any outstanding load, even when both
    // numbers are the same. The server can also reuse an index for another form.
    const previous = this.placedByIdx.get(msg.idx);
    if (previous !== undefined) this.forgetPlaced(previous);
    if (this.skipFormViewCreation(msg)) {
      const refrId = msg.refrId!;
      this.forgetPlaced(refrId);
      const flags = this.trackPlaced(refrId, msg.idx, msg.props);
      this.onceLoad(refrId, flags, (refr: ObjectReference) => {
        if (refr) {
          ObjectReferenceEx.dealWithRef(refr, refr.getBaseObject() as Form);
          if (msg.props) {
            if (msg.props.inventory) {
              ModelApplyUtils.applyModelInventory(refr, msg.props.inventory);
            }
            ModelApplyUtils.applyModelIsOpen(refr, !!msg.props['isOpen']);

            // THORNSWOOD (Thornswood #9062). See ModelApplyUtils.applyModelIsLocked.
            ModelApplyUtils.applyModelIsLocked(refr, refrId, msg.props.isLocked);
            ModelApplyUtils.applyModelLockLatch(refr, refrId, msg.props.lockLatch);
            ModelApplyUtils.applyModelLockLevel(refr, msg.props.lockLevel);

            ModelApplyUtils.applyModelNodeScale(refr, msg.props.setNodeScale);

            ModelApplyUtils.applyModelNodeTextureSet(refr, msg.props.setNodeTextureSet);
          }

          // A create with no props says nothing about the plant. A later
          // flag still counts, including an explicit false for regrowth.
          if (msg.props || flags.hasUpdate) {
            // THORNSWOOD PATCH (Thornswood #2328). Harvested and disabled
            // together, after the scale and textures as the disabled flag
            // was: applied one after the other, the harvested step enabled a
            // reference the server holds disabled on its second stream (see
            // ModelApplyUtils.applyModelIsHarvestedAndDisabled).
            ModelApplyUtils.applyModelIsHarvestedAndDisabled(refr, flags.harvested, flags.disabled);
          }

          if (msg.props) {
            // THORNSWOOD (Thornswood #8582). See ModelApplyUtils.applyModelDestruction.
            ModelApplyUtils.applyModelDestruction(refr, {
              stage: msg.props.destructionStage ?? 0,
              damage: msg.props.destructionDamage ?? 0,
            });

            // TODO: move to a separate module
            const animation = msg.props.lastAnimation;
            if (typeof animation === "string") {
              const refrid = refr.getFormID();

              (async () => {
                for (let i = 0; i < 5; i++) {
                  // retry. pillars in bleakfalls are not reliable for some reason
                  let res2 = ObjectReference.from(Game.getFormEx(refrid))?.playAnimation(animation);
                  if (res2) {
                    break;
                  }
                  await Utility.wait(2);
                }
              })();
            }


            let displayName = msg.props.displayName;

            // keep in sync with spSnippetService.ts
            if (typeof displayName === "string") {

              const replaceValue = refr.getBaseObject()?.getName();

              if (replaceValue !== undefined) {
                displayName = displayName.replace(/%original_name%/g, replaceValue);
              } else {
                logError(this, "Couldn't get a replaceValue for SetDisplayName, refr.getFormID() was", refr.getFormID().toString(16));
              }

              refr.setDisplayName(displayName, true);
              logTrace(this, `calling setDisplayName`, displayName, `for`, refr.getFormID().toString(16));
            }
          }
        } else {
          logError(this, 'Failed to apply model to', refrId.toString(16));
        }
      });
      return;
    }

    logTrace(this, "Create actor");

    const i = this.getIdManager().allocateIdFor(msg.idx);
    if (this.worldModel.forms.length <= i) {
      this.worldModel.forms.length = i + 1;
    }

    let movement: Movement | undefined = undefined;
    // TODO: better check if it is an npc (not an object reference)
    if (msg.refrId !== undefined && msg.refrId >= 0xff000000) {
      movement = {
        pos: msg.transform.pos,
        rot: msg.transform.rot,
        worldOrCell: msg.transform.worldOrCell,
        runMode: 'Standing',
        direction: 0,
        isInJumpState: false,
        isSneaking: false,
        isBlocking: false,
        isWeapDrawn: false,
        isDead: false,
        healthPercentage: 1.0,
        speed: 0,
      };
    }

    const form: FormModel = {
      idx: msg.idx,
      movement,
      numMovementChanges: 0,
      numAppearanceChanges: 0,
      baseId: msg.baseId,
      refrId: msg.refrId,
      isMyClone: msg.isMe,
    };
    this.worldModel.forms[i] = form;

    if (msg.appearance) {
      form.appearance = msg.appearance;
    }

    if (msg.equipment) {
      form.equipment = msg.equipment;
    }

    if (msg.isDead) {
      form.isDead = msg.isDead;
    }

    if (msg.animation) {
      form.animation = msg.animation;
      if (isBedTransition(msg.animation.animEventName)) {
        form.lastBedChange = msg.animation.numChanges;
        form.pendingBed = msg.animation;
      }
    }

    if (msg.props) {
      for (const propName in msg.props) {
        (form as Record<string, unknown>)[propName] = msg.props[propName as keyof CreateActorMessageAdditionalProps];
      }
    }

    msg.customPropsJsonDumps.forEach(element => {
      let parsed: unknown;
      try {
        parsed = JSON.parse(element.propValueJsonDump);
      } catch (e) {
        if (e instanceof SyntaxError) {
          logError(this, "createActor", msg.refrId?.toString(16), "failed to parse custom prop", element.propName, element.propValueJsonDump, e.message);
        } else {
          throw e;
        }
      }
      (form as Record<string, unknown>)[element.propName] = parsed;
    });

    this.changed(form);

    if (msg.isMe) {
      const earlyMenuRequest = this.worldModel.playerCharacterFormIdx < 0 && this.raceMenuRequested;
      this.cancelOwnerSpawn(true);
      const robeForms = (form as Record<string, unknown>)['spellcastingRobes'];
      if (Array.isArray(robeForms)) {
        this.setSpellcastingRobes(robeForms);
      }
      this.raceMenuRequested = earlyMenuRequest;
      this.ownerSpawnTarget = msg.transform;
      this.ownerInventory = msg.props?.inventory ?? msg.equipment?.inv;
      this.ownerUseSpawnEquipment = true;
      // Old owner work may still target the same local reference after a
      // reconnect. Drain it before this snapshot is compared or applied.
      this.ownerInventoryPending = this.sp.getInventoryQueueFence();
      storage['ownerInventorySettling'] = true;
      this.ownerSpawnReady = new Promise<boolean>(resolve => {
        this.finishOwnerSpawn = (ready, replaced) => {
          this.finishOwnerSpawn = undefined;
          resolve(ready);
          if (!replaced) this.notifyOwnerScreen(ready ? 'arrived' : 'failed');
        };
      });
      this.notifyOwnerScreen('spawning');
      this.worldModel.playerCharacterFormIdx = i;
      this.worldModel.playerCharacterRefrId = msg.refrId || 0;
      // Pair the owner snapshot with this exact attachment. Waiting a tick
      // left the previous character's skills available during a switch.
      storage["ownerModel"] = form;
      storage["ownerModelSet"] = true;
      const epoch = this.ownerSpawnEpoch;
      once('update', () => {
        if (epoch === this.ownerSpawnEpoch && this.ownerInventory) {
          setPcInventory(this.ownerInventory);
          this.recordOwnerOutfit('spawn-snapshot');
        }
      });
    }
    const ownerEpoch = this.ownerSpawnEpoch;
    const ownerIsCurrent = () => ownerEpoch === this.ownerSpawnEpoch;

    // TODO: move to a separate module

    if (msg.props && !msg.props.isHostedByOther) {
    }

    // The pack comes from the inventory and what is worn from the equipment
    // record. Since Thornswood #1560 the server writes a new character's
    // record at the moment the character is made, before this packet, so a
    // creation packet carries the clothes in both and the record decides.
    // A new character's packet also says the race menu is open, which is
    // what marks a spawn as creation here.
    const creation = msg.props?.isRaceMenuOpen === true;
    let ownerArrived = false;
    let ownerArrivalCell = 0;
    let ownerBasePrepared = false;
    let initialInventoryLoaded = false;
    // THORNSWOOD PATCH (Thornswood #7628). Every place the outfit check says
    // "not yet" names what it is waiting for, and the check's records carry
    // the last one, so a failed check says which worn piece or pack entry
    // stopped it. Before this a record held at most 32 entries of the pack
    // and of the game, and a reader had to work the difference out by hand
    // from whatever the cut left (#6723).
    const waitFor = (why: string, detail: Record<string, unknown> = {}): false => {
      if (ownerIsCurrent()) { this.ownerOutfitWaiting = { why, ...detail }; }
      return false;
    };
    const ownerIsLoaded = (): boolean => {
      const pc = Game.getPlayer();
      if (!pc?.is3DLoaded()) { return waitFor('3d-not-loaded'); }
      // A returning character can walk away while the same connection's
      // inventory is settling. Only the first arrival needs the spawn cell.
      if (!creation && ownerArrived) { return true; }
      const location = pc.getWorldSpace()?.getFormID() || pc.getParentCell()?.getFormID();
      if (location !== msg.transform.worldOrCell) { return waitFor('spawn-location', { at: location || 0 }); }
      if (pc.getWorldSpace()) {
        // Distance alone can accept a nearby source cell while MoveTo is
        // pending. Check Skyrim's actual loaded cell grid before latching.
        const coordinates = this.sp.getExteriorCellCoordinates(pc.getParentCell()?.getFormID() || 0);
        if (!coordinates || coordinates[0] !== Math.floor(msg.transform.pos[0] / 4096)
          || coordinates[1] !== Math.floor(msg.transform.pos[1] / 4096)) { return waitFor('spawn-cell-grid', { at: coordinates || null }); }
      }
      if (ownerArrived) {
        return pc.getParentCell()?.getFormID() === ownerArrivalCell || waitFor('left-arrival-cell');
      }
      const distance = Math.hypot(pc.getPositionX() - msg.transform.pos[0],
        pc.getPositionY() - msg.transform.pos[1], pc.getPositionZ() - msg.transform.pos[2]);
      ownerArrived = distance < 256;
      if (ownerArrived) { ownerArrivalCell = pc.getParentCell()?.getFormID() || 0; }
      return ownerArrived || waitFor('spawn-distance', { distance: Math.round(distance) });
    };
    const applyPcInv = (): boolean => {
      const pc = Game.getPlayer();
      let inv = this.ownerInventory;
      if (!pc?.is3DLoaded()) { return waitFor('3d-not-loaded'); }
      if (!inv) { return waitFor('no-pack'); }
      if (isBadMenuShown()) { return waitFor('menu-open'); }
      if (Ui.isMenuOpen('RaceSex Menu')) { return waitFor('race-menu-open'); }
      // SetInventory changes ownership. Until login and any initial face
      // menu are ready, saved equipment decides what is worn (#6619).
      if (this.ownerUseSpawnEquipment && msg.equipment) {
        const original = msg.props?.inventory ?? msg.equipment.inv;
        const refreshed = inv !== original;
        const inOriginal = (piece: Inventory['entries'][0]) => original.entries.some(entry =>
          entry.count > 0 && inventoryEntriesEqual(entry, piece, true, true));
        const slots = (id: number) => Armor.from(Game.getFormEx(id))?.getSlotMask() ?? 0;
        let replacedSlots = 0;
        inv = JSON.parse(JSON.stringify(inv)) as Inventory;
        for (const entry of inv.entries) {
          if (!entry.worn && !entry.wornLeft) { continue; }
          // A new item can carry its own equip instruction in a later pack.
          if (refreshed && entry.count > 0 && !inOriginal(entry) && !msg.equipment.inv.entries.some(
            piece => inventoryEntriesEqual(piece, entry, true, true))) {
            replacedSlots |= slots(entry.baseId);
            continue;
          }
          delete entry.worn; delete entry.wornLeft;
        }
        // Incoming equipment echoes update the live model while loading.
        // Restore the original saved snapshot, not that transient model.
        for (const equipped of msg.equipment.inv.entries) {
          if (equipped.count <= 0 || (!equipped.worn && !equipped.wornLeft)) { continue; }
          if (replacedSlots && (slots(equipped.baseId) & replacedSlots)) { continue; }
          const owned = inv.entries.find(entry => entry.count > 0 && !entry.worn && !entry.wornLeft && inventoryEntriesEqual(entry, equipped, true, true));
          // A later pack can remove a saved piece. A piece missing from
          // the original snapshot still has to arrive before we can finish.
          if (!owned && refreshed && inOriginal(equipped)) { continue; }
          if (!owned) { return waitFor('worn-piece-not-in-pack', { entry: outfitEntry(equipped) }); }
          if (owned.count > 1) { inv.entries.push({...owned, count: owned.count - 1}); owned.count = 1; }
          owned.worn = equipped.worn; owned.wornLeft = equipped.wornLeft;
        }
      }
      // Base-container reset queues a full removal. Wait for that removal
      // before calculating additions, otherwise retained starter pieces can
      // be omitted from the diff and removed by the older native job.
      if (this.ownerInventoryPending) {
        // Wait for execution, not the desired result. Paused natives can
        // reject a batch, and a newer snapshot can supersede its contents.
        if (!this.ownerInventoryPending()) { return waitFor('native-queue'); }
        this.ownerInventoryPending = undefined;
      }
      if (!ownerBasePrepared && initialInventoryLoaded) {
        acceptPreloadedInventoryBase(pc);
        ownerBasePrepared = true;
      }
      if (!ownerBasePrepared) {
        try { resetInventoryBase(pc); }
        finally {
          ownerBasePrepared = true;
          this.ownerInventoryPending = this.sp.getInventoryQueueFence();
        }
        return waitFor('container-reset');
      }
      const actual = getInventory(pc);
      setPcInventory(inv);
      const packDiff = getDiff(inv, actual, true, true).entries;
      if (packDiff.length !== 0) {
        // Even a partial apply that throws may have queued earlier entries.
        // Fence those entries before the next diff so they cannot duplicate.
        try { applyInventory(pc, inv, false, true); }
        finally { this.ownerInventoryPending = this.sp.getInventoryQueueFence(); }
        // A positive count is what the game still lacks, a negative one
        // what it holds that the pack does not.
        return waitFor('pack-entries', { entries: packDiff.map(outfitEntry) });
      }
      let ready = true;
      const takingOff: number[] = [], puttingOn: number[] = [], notInGame: number[] = [];
      // Inventory ownership and saved equipment are separate records. Restore
      // deliberate unequips too, without deleting owned items.
      for (const entry of actual.entries) {
        if (entry.count <= 0 || (!entry.worn && !entry.wornLeft)) { continue; }
        const item = Game.getFormEx(entry.baseId);
        if (!item || Ammo.from(item)) { continue; }
        const expected = inv.entries.filter(value => value.count > 0 && value.baseId === entry.baseId);
        if (Weapon.from(item)) {
          if (entry.worn && !expected.some(value => value.worn)) { pc.unequipItemEx(item, 1, false); ready = false; takingOff.push(entry.baseId); }
          if (entry.wornLeft && !expected.some(value => value.wornLeft)) { pc.unequipItemEx(item, 2, false); ready = false; takingOff.push(entry.baseId); }
        } else if (!expected.some(value => value.worn || value.wornLeft)) {
          pc.unequipItem(item, false, true); ready = false; takingOff.push(entry.baseId);
        }
      }
      for (const entry of inv.entries) {
        if (entry.count <= 0 || (!entry.worn && !entry.wornLeft)) { continue; }
        const item = Game.getFormEx(entry.baseId);
        if (!item) { ready = false; notInGame.push(entry.baseId); continue; }
        if (Ammo.from(item)) { continue; }
        const weapon = Weapon.from(item);
        const equipped = weapon
          ? ((!entry.worn || pc.getEquippedWeapon(false)?.getFormID() === entry.baseId)
            && (!entry.wornLeft || pc.getEquippedWeapon(true)?.getFormID() === entry.baseId))
          : pc.isEquipped(item);
        if (!equipped) {
          if (pc.getItemCount(item) > 0) {
            if (weapon) {
              if (entry.worn) { pc.equipItemEx(item, 1, false, false); }
              if (entry.wornLeft) { pc.equipItemEx(item, 2, false, false); }
            } else { pc.equipItem(item, false, true); }
            puttingOn.push(entry.baseId);
          } else { notInGame.push(entry.baseId); }
          ready = false;
        }
      }
      // Base-ID equip checks cannot distinguish improved or enchanted copies.
      // Refuse readiness if the wrong instance is worn; retain all metadata.
      const worn = (inventory: Inventory): Inventory => ({ entries: inventory.entries.filter(entry =>
        entry.count > 0 && (entry.worn || entry.wornLeft) && !Ammo.from(Game.getFormEx(entry.baseId))) });
      if (!ready) {
        if (!creation && (takingOff.length || puttingOn.length)) {
          this.ownerInventoryPending = this.sp.getInventoryQueueFence();
        }
        return waitFor('worn-pieces', { takingOff, puttingOn, notInGame });
      }
      const wrongCopies = getDiff(worn(inv), worn(getInventory(pc)), false, true).entries;
      if (wrongCopies.length !== 0) { return waitFor('worn-copies', { entries: wrongCopies.map(outfitEntry) }); }
      if (ownerIsCurrent()) {
        // A later face menu checks this settled pack until a new one arrives.
        if (this.ownerUseSpawnEquipment) { this.ownerInventory = inv; }
        this.ownerOutfitWaiting = undefined;
      }
      return true;
    };
    if (msg.isMe) { this.ownerOutfitIsReady = () => ownerIsCurrent() && ownerIsLoaded() && applyPcInv(); }
    if (msg.isMe && (msg.props?.isRaceMenuOpen || this.raceMenuRequested)) {
      this.onSetRaceMenuOpenMessage({ message: { t: MsgType.SetRaceMenuOpen, open: true } });
    }

    let appearancePrepared = false;
    const prepareOwnerAppearance = async (): Promise<void> => {
      if (!appearancePrepared && msg.appearance) {
        applyAppearanceToPlayer(msg.appearance);
        await Utility.wait(0.25);
      }
      appearancePrepared = true;
    };
    const settleOwner = async (): Promise<void> => {
      try {
        if (!ownerIsCurrent()) { return; }
        await prepareOwnerAppearance();
        // Thornswood #6721. A returning character used to wait a second
        // after every batch, even when the game finished it in one update.
        // Recheck on completion once per step. A refused operation or an
        // unchanged pack still uses the existing bounded retry schedule.
        const checked = new Set<string>();
        for (let attempt = 1; attempt <= 120 && ownerIsCurrent(); attempt++) {
          try {
            if ([1, 5, 30, 120].includes(attempt)) { this.recordOwnerOutfit('outfit-wait-' + attempt); }
            if (ownerIsLoaded() && applyPcInv()) {
              const pc = Game.getPlayer()!;
              if (msg.equipment) {
                syncSpellEquipment(pc, msg.equipment.leftSpell, SpellType.Left);
                syncSpellEquipment(pc, msg.equipment.rightSpell, SpellType.Right);
                syncSpellEquipment(pc, msg.equipment.voiceSpell, SpellType.Voice);
                syncSpellEquipment(pc, msg.equipment.instantSpell, SpellType.Instant);
              }
              pc.queueNiNodeUpdate();
              logTrace(this, 'Owner inventory and outfit ready at attempt', attempt);
              this.recordOwnerOutfit('outfit-ready');
              this.ownerSpawnSettled = true;
              if ((globalThis as any).__thornswoodObservationStage === 'restoring') {
                (globalThis as any).__thornswoodObservationOwnerReady = true;
              }
              delete (globalThis as any).__thornswoodSelectionStage;
              this.finishOwnerSpawn?.(true);
              if (!this.raceMenuRequested) { this.releaseOwnerInventory(); }
              return;
            }
          } catch (e) {
            if (attempt === 1) { logError(this, 'Retrying owner outfit after native failure', e); }
          }
          const pending = this.ownerInventoryPending;
          const step = this.ownerOutfitWaiting?.why;
          if (!creation && pending && typeof step === 'string' && !checked.has(step) &&
              ['native-queue', 'container-reset', 'pack-entries', 'worn-pieces'].includes(step)) {
            checked.add(step);
            const start = Date.now();
            do {
              await new Promise<void>(resume => once('update', resume));
              const elapsed = Date.now() - start;
              if (!ownerIsCurrent() || elapsed < 0 || elapsed >= 1000) break;
            } while (!pending());
          } else {
            await Utility.wait(1);
          }
        }
      } catch (e) { logError(this, 'Owner outfit loading failed', e); }
      if (ownerIsCurrent()) {
        logError(this, 'Owner inventory or outfit did not finish loading; face menu stays closed');
        await this.endFailedOwnerSpawn('outfit-failed', ownerIsCurrent);
      }
    };

    if (msg.isMe && msg.props && msg.props.learnedSpells) {
      const learnedSpells = msg.props.learnedSpells;

      once('update', () => {
        if (!ownerIsCurrent()) { return; }
        Utility.wait(1).then(() => {
          if (!ownerIsCurrent()) { return; }
          const player = Game.getPlayer();

          if (player) {
            removeAllSpells(player);
            learnSpells(player, learnedSpells);
            logTrace(this,
              `player learnedSpells:`, JSON.stringify(learnedSpells),
            );
          }
        });
      });
    }

    // THORNSWOOD PATCH (Thornswood #4579). What disenchanting taught this
    // character, kept by the server, marked known in this fresh game.
    if (msg.isMe && msg.props && msg.props.learnedEnchantments) {
      const learnedEnchantments = msg.props.learnedEnchantments;
      once('update', () => {
        if (!ownerIsCurrent()) { return; }
        const marked = markEnchantmentsKnown(learnedEnchantments);
        logTrace(this,
          `player learnedEnchantments:`, JSON.stringify(learnedEnchantments), `marked`, marked,
        );
      });
    }

    if (msg.isMe) {
      if (msg.props?.isDead) {
        once("update", () => {
          this.controller.emitter.emit("applyDeathStateEvent", {
            actor: Game.getPlayer()!,
            isDead: true
          });
        });
      }
    }

    if (msg.isMe) {
      const spawnTask = { running: false };
      once('update', () => {
        if (!ownerIsCurrent()) { return; }
        // Use MoveRefrToPosition to spawn if possible (not in main menu)
        // In case of connection lost this is essential
        if (!spawnTask.running) {
          spawnTask.running = true;
          logTrace(this, 'Using moveRefrToPosition to spawn player');
          (async () => {
            try {
              if (creation) {
                // Prepare while still at the source location. Entering the hall
                // must not reveal the old empty inventory for several frames.
                await prepareOwnerAppearance();
                let prepared = false;
                for (let attempt = 0; attempt < 1200 && ownerIsCurrent(); ++attempt) {
                  // Retain a valid arrival if the loaded save already is here.
                  ownerIsLoaded();
                  try { if (applyPcInv()) { prepared = true; break; } }
                  catch (e) { if (attempt === 0) { logError(this, "Retrying inventory before entering creation", e); } }
                  await Utility.wait(0.1);
                }
                if (!prepared || !ownerIsCurrent()) {
                  if (ownerIsCurrent()) { await this.endFailedOwnerSpawn('creation-failed', ownerIsCurrent); }
                  return;
                }
              }
              for (let attempt = 0; attempt < 120 && ownerIsCurrent(); attempt++) {
                TESModPlatform.moveRefrToPosition(
                  Game.getPlayer(),
                  Cell.from(Game.getFormEx(msg.transform.worldOrCell)),
                  WorldSpace.from(Game.getFormEx(msg.transform.worldOrCell)),
                  msg.transform.pos[0], msg.transform.pos[1], msg.transform.pos[2],
                  msg.transform.rot[0], msg.transform.rot[1], msg.transform.rot[2],
                );
                await Utility.wait(1);
                if (!ownerIsCurrent()) { return; }
                // Preparation may have latched a nearby source cell. Refresh
                // after an actual move crosses its exterior boundary.
                if (ownerArrived && Game.getPlayer()?.getParentCell()?.getFormID() !== ownerArrivalCell) {
                  ownerArrived = false;
                  ownerArrivalCell = 0;
                }
                if (ownerIsLoaded()) {
                  // THORNSWOOD PATCH (Thornswood #9522). No save was loaded, so
                  // nothing else tells the game's menus that a live world began:
                  // after a return to the main menu every menu paused the game.
                  this.sp.mpClientPlugin.worldEntered();
                  await settleOwner();
                  return;
                }
              }
            } catch (e) { logError(this, 'Owner movement failed', e); }
            if (ownerIsCurrent()) {
              logError(this, 'Owner never arrived at the spawn position');
              await this.endFailedOwnerSpawn('arrival-failed', ownerIsCurrent);
            }
          })();
        }

        if (msg.props) {
          const baseActorValues = new Map<string, unknown>([
            ['healRate', msg.props.healRate],
            ['healRateMult', msg.props.healRateMult],
            ['health', msg.props.health],
            ['magickaRate', msg.props.magickaRate],
            ['magickaRateMult', msg.props.magickaRateMult],
            ['magicka', msg.props.magicka],
            ['staminaRate', msg.props.staminaRate],
            ['staminaRateMult', msg.props.staminaRateMult],
            ['stamina', msg.props.stamina],
            ['healthPercentage', msg.props.healthPercentage],
            ['staminaPercentage', msg.props.staminaPercentage],
            ['magickaPercentage', msg.props.magickaPercentage],
          ]);

          const player = Game.getPlayer();
          if (player) {
            baseActorValues.forEach((value, key) => {
              if (typeof value === 'number') {
                if (key.includes('Percentage')) {
                  const subKey = key.replace('Percentage', '');
                  const subValue = baseActorValues.get(subKey);
                  if (typeof subValue === 'number') {
                    setActorValuePercentage(player, subKey, value);
                  }
                } else {
                  player.setActorValue(key, value);
                }
              }
            });
            // A derived view may already have arrived while spawning. This
            // native bootstrap has just replaced the base, so reapply the
            // current skill totals on the first ready frame.
            (globalThis as any).Thornswood?.playerBaseBootstrapped?.();
          }
        }
      });
      once('tick', () => {
        once('tick', () => {
          if (!ownerIsCurrent()) { return; }
          if (!spawnTask.running) {
            /*
              THORNSWOOD PATCH. Let the other spawn path have it.

              There are two ways to spawn here and they race. The one above
              uses moveRefrToPosition and is what the comment on it calls the
              one to use if possible, not in the main menu. This one loads a
              save that SkyrimPlatform writes on the spot, carrying the
              server's load order and appearance, which is how a stock SkyMP
              install builds a character out of nothing at the main menu.

              Both are guarded by the same flag, so whichever fires first
              wins. tick fires during a loading screen and update does not, so
              this one wins on this build every time.

              It should not. po3_StartOnSave has already loaded the real save
              before the server ever answers, so the character is in the world
              with their own face and their own pack, and this asks Skyrim to
              revert all of it and load a synthetic save on top. Papyrus gets
              as far as 'Reverting game' and stops. That is the infinite
              loading screen.

              So when there is already a game to be in, this stands down and
              the update above moves the character instead. At an actual main
              menu, which is the case this was written for, nothing changes.
            */
            /*
              Asked without calling into the game, which is the whole reason
              the first version of this never fired.

              This runs from a tick handler, and tick handlers are dispatched
              without a Papyrus virtual machine, so Ui.isMenuOpen and
              Game.getPlayer do not answer here, they throw. The catch turned
              every throw into 'not in a game', which is the answer that lets
              the save reload through, so the check could never once have said
              yes.

              Both flags below are plain JavaScript, written by code that does
              run with a virtual machine.
            */
            let alreadyInAGame = false;
            try {
              const g = globalThis as any;
              alreadyInAGame = !!g.__thornswoodObservationStage || !!g.__thornswoodSelectionStage || !!g.__thornswoodInWorld ||
                               (Number(g.__thornswoodUncausedLoad) || 0) > 0;
            } catch (e) {
              alreadyInAGame = false;
            }
            if (alreadyInAGame) {
              return;
            }

            spawnTask.running = true;

            let loadOrder = new Array<string>();
            for (let i = 0; i < this.sp.Game.getModCount(); ++i) {
              loadOrder.push(this.sp.Game.getModName(i));
            }
            // THORNSWOOD PATCH. Light plugins (ESL, ESL-flagged ESP) are not in
            // getModName's list. A face part from one, like a KhisartinBeards
            // beard (0xFE029827), names its plugin by light index, so the save
            // lists them too, in the game's light order.
            let lightLoadOrder = new Array<string>();
            for (let i = 0; i < this.sp.Game.getLightModCount(); ++i) {
              lightLoadOrder.push(this.sp.Game.getLightModName(i));
            }

            logTrace(this, `loading game in world/cell`, msg.transform.worldOrCell.toString(16));
            const loadGameService = this.controller.lookupListener(LoadGameService);
            // A reopened RaceMenu may belong to an unfinished save with
            // named provisions or other item metadata. The synthetic save
            // can encode only basic items. Settle the original inventory
            // through the normal owner path before opening RaceMenu.
            const inventory = this.ownerInventory;
            const initialInventory = creation && inventory?.entries.every(entry =>
              Object.keys(entry).every(key =>
                key === 'baseId' || key === 'count' || key === 'worn' || key === 'wornLeft'))
              ? inventory : undefined;
            loadGameService.loadGame(
              msg.transform.pos,
              msg.transform.rot,
              msg.transform.worldOrCell,
              msg.appearance
                ? {
                  name: msg.appearance.name,
                  raceId: msg.appearance.raceId,

                  // TODO: In types, isFemale is under face, but in the reality SP expects it here. Fix required.
                  // @ts-expect-error
                  isFemale: msg.appearance.isFemale,

                  face: {
                    hairColor: msg.appearance.hairColor,
                    bodySkinColor: msg.appearance.skinColor,
                    headTextureSetId: msg.appearance.headTextureSetId,
                    headPartIds: msg.appearance.headpartIds,
                    presets: msg.appearance.presets
                  },
                }
                : undefined,
              loadOrder,
              // The server's clock comes as the game connects, before any actor (#9083).
              { minutes: 0, seconds: 0, hours: this.controller.lookupListener(TimeService).getTime()?.newGameHourValue ?? 0 },
              initialInventory,
              lightLoadOrder
            );
            initialInventoryLoaded = !!initialInventory;
            once('update', () => { void settleOwner(); });
          }
        });
      });
    }
  }

  private onDestroyActorMessage(event: ConnectionMessage<DestroyActorMessage>): void {
    const msg = event.message;

    // Older servers send a destroy even for placed objects with no FormView.
    const placed = this.masterRefFlags.get(msg.refrId);
    if (placed) {
      if (placed.idx === msg.idx) this.forgetPlaced(msg.refrId);
      return;
    }
    const i = this.getIdManager().getId(msg.idx);
    // A late destroy may name a slot now occupied by a door or actor.
    if (i < 0 || this.worldModel.forms[i]?.refrId !== msg.refrId) return;
    this.worldModel.forms[i] = undefined;
    getViewFromStorage()?.syncFormArray(this.worldModel);

    // Shrink to fit
    while (1) {
      const length = this.worldModel.forms.length;
      if (!length) {
        break;
      }
      if (this.worldModel.forms[length - 1]) {
        break;
      }
      this.worldModel.forms.length = length - 1;
    }

    if (this.worldModel.playerCharacterFormIdx === i) {
      this.cancelOwnerSpawn();
      this.worldModel.playerCharacterFormIdx = -1;
      this.worldModel.playerCharacterRefrId = 0;

      // TODO: move to a separate module
      once('update', () => Game.quitToMainMenu());
    }

    this.getIdManager().freeIdFor(msg.idx);
  }

  private onUpdateMovementMessage(event: ConnectionMessage<UpdateMovementMessage>): void {
    const msg = event.message;

    const i = this.getIdManager().getId(msg.idx);

    const form = this.worldModel.forms[i];

    if (form === undefined) {
      logError(this, `onUpdateMovementMessage - Form with idx`, msg.idx, `not found`);
      return;
    }

    // THORNSWOOD (Thornswood #6247). Moves come when they change, so one the
    // server sent before the newest one taken but that arrived after it
    // would stay as the actor's place: nothing follows to correct it.
    const moveSeq = msg.data.moveSeq;
    if (typeof moveSeq === 'number') {
      if (typeof form.lastMoveSeq === 'number' && moveSeq <= form.lastMoveSeq) {
        return;
      }
      form.lastMoveSeq = moveSeq;
    }

    // Thornswood #9498. A world change rebuilds views from these models.
    // moveStart is never relayed. Retire the previous resting pose here,
    // only after accepting a step, before a fresh view can replay it.
    const mode = msg.data.runMode;
    if (form.animation && form.appearance && !form.isMyClone && !form.thornswoodMount &&
        (mode === 'Walking' || mode === 'Running' || mode === 'Sprinting') &&
        endsOnFootstep(form.animation.animEventName)) {
      form.animation = undefined;
    }
    form.movement = msg.data;
    if (!form.numMovementChanges) {
      form.numMovementChanges = 0;
    }
    form.numMovementChanges++;
    this.changed(form);
  }

  private onUpdateAnimationMessage(event: ConnectionMessage<UpdateAnimationMessage>): void {
    const msg = event.message;

    const i = this.getIdManager().getId(msg.idx);

    const form = this.worldModel.forms[i];

    if (form === undefined) {
      logError(this, `onUpdateAnimationMessage - Form with idx`, msg.idx, `not found`);
      return;
    }

    // Thornswood #9525. An older server may deliver a duplicate or a late
    // enter after the exit. Compare bed changes only. An unrelated later
    // idle might already have arrived before the reliable exit.
    if (isBedTransition(msg.data.animEventName)) {
      if (form.lastBedChange !== undefined && msg.data.numChanges <= form.lastBedChange) {
        return;
      }
      form.lastBedChange = msg.data.numChanges;
      form.pendingBed = msg.data;
      if (form.animation && form.animation.numChanges > msg.data.numChanges) {
        this.changed(form);
        return;
      }
    }
    form.animation = msg.data;
    this.changed(form);
  }

  private onUpdateAppearanceMessage(event: ConnectionMessage<UpdateAppearanceMessage>): void {
    const msg = event.message;

    const i = this.getIdManager().getId(msg.idx);

    const form = this.worldModel.forms[i];

    if (form === undefined) {
      logError(this, `onUpdateAppearanceMessage - Form with idx`, msg.idx, `not found`);
      return;
    }

    form.appearance = msg.data || undefined;
    if (!form.numAppearanceChanges) {
      form.numAppearanceChanges = 0;
    }
    form.numAppearanceChanges++;
    this.changed(form);

    const newAppearance = msg.data;

    if (i === this.getMyActorIndex() && newAppearance) {
      this.controller.once("update", () => {
        applyAppearanceToPlayer(newAppearance);
        logTrace(this, "Applied appearance to the player");
      });
    }
  }

  private onUpdateEquipmentMessage(event: ConnectionMessage<UpdateEquipmentMessage>): void {
    const msg = event.message;

    const i = this.getIdManager().getId(msg.idx);

    const form = this.worldModel.forms[i];

    if (form === undefined) {
      logError(this, `onUpdateEquipmentMessage - Form with idx`, msg.idx, `not found`);
      return;
    }

    form.equipment = msg.data;
    this.changed(form);
  }

  private onFerryCarryPose(msg: UpdatePropertyMessage, data: unknown): void {
    const owner = this.getMyRemoteRefrId();
    if (!owner || (msg.refrId !== owner && msg.refrId + 0x100000000 !== owner) || !data || typeof data !== 'object') return;
    const { pos, worldOrCell, teleportSeq } = data as { pos?: unknown; worldOrCell?: number; teleportSeq?: number };
    if (!Array.isArray(pos) || pos.length !== 3 || !pos.every(Number.isFinite) ||
        typeof worldOrCell !== 'number' || !Number.isInteger(worldOrCell) ||
        typeof teleportSeq !== 'number' || !Number.isInteger(teleportSeq)) return;
    const epoch = this.ownerSpawnEpoch;
    once('update', () => {
      if (epoch !== this.ownerSpawnEpoch || this.getMyRemoteRefrId() !== owner ||
          teleportSeq <= this.getCarriedOutTeleportSeq()) return;
      const world = WorldSpace.from(Game.getFormEx(worldOrCell));
      // The front compiles against the previous public SP type package during
      // CI; this newly paired native is present in the release's actual DLL.
      const carry = (TESModPlatform as unknown as { carryFerryPlayer?: (world: WorldSpace, x: number, y: number, z: number) => boolean }).carryFerryPlayer;
      if (world && carry && carry(world, pos[0], pos[1], pos[2])) {
        storage[carriedOutTeleportSeqKey] = teleportSeq;
        delete storage['thornswoodTeleportArrival'];
      }
    });
  }

  private onUpdatePropertyMessage(event: ConnectionMessage<UpdatePropertyMessage>): void {
    const msg = event.message;
    const msgData = this.extractUpdatePropertyMessageData(msg);
    if (msg.propName === 'recoveredTeleport') {
      // Only the server can confirm a long move back from under the map.
      // A delayed receipt for an older move must not clear a newer target.
      const owner = this.getMyRemoteRefrId();
      if (owner && (msg.refrId === owner || msg.refrId + 0x100000000 === owner) &&
          typeof msgData === 'number' && msgData > 0 && msgData === this.getCarriedOutTeleportSeq()) {
        delete storage['thornswoodTeleportArrival'];
      }
      return;
    }
    if (msg.propName === 'ferryCarryPose') { this.onFerryCarryPose(msg, msgData); return; }

    // THORNSWOOD (Thornswood #10234). An actor the plugins place has a form
    // here like any other, but its properties name it by its plugin id, and
    // every one of them ended in the branch below, which knows only what a
    // chest, a door or a plant has. So such a horse never learned who rides
    // it, and its rider's own game kept putting it where the server had it.
    if (this.skipFormViewCreation(msg) && placedReferenceProps.has(msg.propName)) {
      const refrId = msg.refrId;
      if (msg.propName === 'isHarvested' || msg.propName === 'disabled' || msg.propName === 'isDisabled') {
        // #6253 omits Create for an untouched plant. Its first news may
        // be the pick itself. Store both flags at receipt, not when Skyrim
        // eventually returns the reference to a pending create (#11252).
        const current = this.masterRefFlags.get(refrId);
        const other = this.placedByIdx.get(msg.idx);
        if ((current && current.idx !== msg.idx) || (other !== undefined && other !== refrId)) return;
        if (!current && this.worldModel.forms[this.getIdManager().getId(msg.idx)]) return;
        const flags = current ?? this.trackPlaced(refrId, msg.idx);
        flags.hasUpdate = true;
        if (msg.propName === 'isHarvested') flags.harvested = !!msgData;
        else flags.disabled = !!msgData;
        if (!flags.loading) {
          this.onceLoad(refrId, flags, refr => {
            ModelApplyUtils.applyModelIsHarvestedAndDisabled(refr, flags.harvested, flags.disabled);
          });
        }
        return;
      }
      once('update', () => {
        const refr = ObjectReference.from(Game.getFormEx(refrId));
        if (!refr) {
          logError(this, 'UpdateProperty: refr not found');
          return;
        }
        if (msg.propName === 'inventory') {
          ModelApplyUtils.applyModelInventory(refr, msgData as Inventory);
        } else if (msg.propName === 'isOpen') {
          ModelApplyUtils.applyModelIsOpen(refr, !!msgData);
        } else if (msg.propName === 'destruction') {
          ModelApplyUtils.applyModelDestruction(refr, msgData as DestructionModel);
        } else if (msg.propName === 'isLocked') {
          // THORNSWOOD (Thornswood #9062). See ModelApplyUtils.applyModelIsLocked.
          ModelApplyUtils.applyModelIsLocked(refr, refrId, msgData as boolean | null);
        } else if (msg.propName === 'lockLatch') {
          ModelApplyUtils.applyModelLockLatch(refr, refrId, msgData === true);
        } else if (msg.propName === 'lockLevel') {
          // THORNSWOOD (Thornswood #9672). See ModelApplyUtils.applyModelLockLevel.
          ModelApplyUtils.applyModelLockLevel(refr, msgData as number);
        }
      });
      return;
    }
    const i = this.getIdManager().getId(msg.idx);
    const form = this.worldModel.forms[i];
    // An idx is given to another form once its own is gone. The server adds
    // 0x100000000 to a placed form's id when it creates it, and not here.
    if (!form || (typeof msg.refrId === 'number' &&
        form.refrId !== msg.refrId && form.refrId !== msg.refrId + 0x100000000)) {
      return;
    }
    if (msg.propName === 'placedTransform') {
      if (!form.movement || form.refrId !== msg.refrId || !msgData) {
        return;
      }
      const { pos, rot, worldOrCell } = msgData as Transform;
      const isPoint = (p: unknown) => Array.isArray(p) && p.length === 3 && p.every(Number.isFinite);
      if (!isPoint(pos) || !isPoint(rot) || !Number.isInteger(worldOrCell)) {
        return;
      }
      form.placedTransform = { pos, rot, worldOrCell };
      // Keep the spawn target current even if the local reference is not ready.
      Object.assign(form.movement, form.placedTransform);
      this.changed(form);
      return;
    }
    (form as Record<string, unknown>)[msg.propName] = msgData;
    if (msg.propName === "thornswoodMount" && i === this.worldModel.playerCharacterFormIdx &&
        msgData !== this.departingHorse) this.departingHorse = 0;
    // THORNSWOOD (Thornswood #10547). What our own character may cast in
    // changed while it stands here: a faction took it in, or let it go.
    if (msg.propName === 'spellcastingRobes' && Array.isArray(msgData)
        && i === this.worldModel.playerCharacterFormIdx) {
      this.setSpellcastingRobes(msgData);
    }
    // THORNSWOOD (Thornswood #6247). See FormModel.numHostedByOtherChanges.
    if (msg.propName === 'isHostedByOther') {
      form.numHostedByOtherChanges = (form.numHostedByOtherChanges || 0) + 1;
    }
    // THORNSWOOD (Thornswood #9062). See FormModel.numLockChanges.
    if (msg.propName === 'isLocked' || msg.propName === 'lockLatch' || msg.propName === 'lockLevel') {
      form.numLockChanges = (form.numLockChanges || 0) + 1;
    }
    this.changed(form);
  }

  /*
    THORNSWOOD (Thornswood #6254). Every write to a form in the world model
    ends here. FormView updates a form's view on the frame after this and
    otherwise only for what moves without the server (FormView.wants), so a
    write that does not come here is not drawn until something else does.
  */
  private changed(form: FormModel): void {
    form.numChanges = (form.numChanges || 0) + 1;
  }

  private onDeathStateContainerMessage(event: ConnectionMessage<DeathStateContainerMessage>): void {
    const msg = event.message;

    logTrace(this, `Received death state:`, JSON.stringify(msg.tIsDead));

    const id = this.getIdManager().getId(msg.tIsDead.idx);
    const form = this.worldModel.forms[id];

    if (form === undefined) {
      logError(this, `onDeathStateContainerMessage - Form with idx`, msg.tIsDead.idx, `not found`);
      return;
    }

    if (msg.tIsDead.propName !== nameof<FormModel>('isDead')) {
      logError(this, `onDeathStateContainerMessage - Invalid propName`, msg.tIsDead.propName);
      return;
    }

    const msgData = this.extractUpdatePropertyMessageData(msg.tIsDead);
    if (typeof msgData !== 'boolean') {
      logError(this, `onDeathStateContainerMessage - Invalid data`, msgData);
      return;
    }

    if (msg.tChangeValues) {
      this.onChangeValuesMessage({ message: msg.tChangeValues });
    } else if (form.serverNpcHealth && msgData) {
      form.healthPercentage = 0;
      this.changed(form);
    }
    once('update', () => this.onUpdatePropertyMessage({ message: msg.tIsDead }));

    if (msg.tTeleport) {
      this.onTeleportMessage({ message: msg.tTeleport });
    }

    once('update', () => {
      const actor =
        id === this.getWorldModel().playerCharacterFormIdx
          ? Game.getPlayer()!
          : Actor.from(Game.getFormEx(remoteIdToLocalId(form.refrId ?? 0)));
      if (actor) {
        try {
          this.controller.emitter.emit("applyDeathStateEvent", {
            actor: actor,
            isDead: msgData,
            // Thornswood #9716. The server sends the last move just after
            // death. Read it here on update, after both packets can arrive.
            deathPlace: msgData && form.serverNpcHealth && form.movement?.isDead && !msg.tTeleport
              ? form.movement : undefined,
          });
        } catch (e) {
          if (e instanceof RespawnNeededError) {
            actor.disableNoWait(false);
            actor.delete();
          } else {
            throw e;
          }
        }
      }
    });
  }

  // Thornswood #4507. The server picked a killmove for a melee hit that
  // kills. It comes before the death, so DeathService knows the death comes
  // by the pair when it arrives.
  private onKillMoveMessage(event: ConnectionMessage<KillMoveMessage>): void {
    const msg = event.message;
    const actorOf = (idx: number): Actor | null => {
      const id = this.getIdManager().getId(idx);
      if (id === this.getWorldModel().playerCharacterFormIdx) {
        return Game.getPlayer();
      }
      const form = this.worldModel.forms[id];
      if (form === undefined || !form.refrId) {
        return null;
      }
      return Actor.from(Game.getFormEx(remoteIdToLocalId(form.refrId)));
    };
    once('update', () => {
      const attacker = actorOf(msg.idx);
      const target = actorOf(msg.targetIdx);
      if (!attacker || !target) {
        logTrace(this, `onKillMoveMessage - actors not here`, msg.idx, msg.targetIdx);
        return;
      }
      this.controller.emitter.emit("applyKillMoveEvent", { attacker, target, idle: msg.idle });
    });
  }

  suspendForDetachedObservation(): void {
    this.cancelOwnerSpawn();
    this.masterRefFlags.clear();
    this.placedByIdx.clear();
    this.worldModel.forms = [];
    this.worldModel.playerCharacterFormIdx = -1;
    this.worldModel.playerCharacterRefrId = 0;
    storage["hosted"] = [];
    storage["idManager"] = new IdManager();
    storage["ownerInventorySettling"] = true;
  }

  private handleConnectionAccepted(): void {
    this.cancelOwnerSpawn();
    this.masterRefFlags = new Map();
    this.placedByIdx = new Map();
    // THORNSWOOD. A new connection starts at 0, as the server does when it
    // attaches the character (PartOne::SetUserActor).
    storage[carriedOutTeleportSeqKey] = 0;
    this.worldModel.forms = [];
    this.worldModel.playerCharacterFormIdx = -1;
    this.worldModel.playerCharacterRefrId = 0;

    logTrace(this, "Handle connection accepted");
  }

  private onChangeValuesMessage(event: ConnectionMessage<ChangeValuesMessage>): void {
    const msg = event.message;
    const id = this.getIdManager().getId(msg.idx);
    const form = this.worldModel.forms[id];
    if (form?.serverNpcHealth && typeof msg.data.health === "number") {
      // Movement can be unordered. Reliable health stays on the model even
      // if the NPC's view is waiting to spawn or a movement packet is late.
      form.healthPercentage = msg.data.health;
      this.changed(form);
    }

    if (form?.serverNpcHealth && msg.data.magicka === undefined &&
        msg.data.stamina === undefined) {
      return;
    }
    once('update', () => {
      if (this.getIdManager().getId(msg.idx) !== id || this.worldModel.forms[id] !== form) {
        return;
      }
      const refr = id === this.getMyActorIndex() ? Game.getPlayer() : getObjectReference(id);
      const ac = Actor.from(refr);
      if (!ac) {
        return;
      }

      const { health, stamina, magicka } = msg.data;
      if (!form?.serverNpcHealth && typeof health === "number") {
        setActorValuePercentage(ac, 'health', health);
        // #8899. The native maximum can round a point differently. Resume
        // sampling only once this owner has actually applied this answer.
        if (form && form.isMyClone && id === this.getMyActorIndex()) {
          this.controller.emitter.emit('ownerHealthApplied', {
            form, message: msg, health: ac.getActorValuePercentage('health')
          });
        }
      }
      if (typeof stamina === "number") {
        setActorValuePercentage(ac, 'stamina', stamina);
      }
      if (typeof magicka === "number") {
        setActorValuePercentage(ac, 'magicka', magicka);
      }
    });
  }

  private cancelOwnerSpawn(replaced = false): void {
    // Owner destruction, a replacement and every connection reset all
    // pass here. Invalidate the snapshot even when no update follows.
    storage["ownerModelSet"] = false;
    delete storage["ownerModel"];
    this.departingHorse = 0;
    this.mountAttempts.clear();
    this.mountedLocals.clear();
    this.sp.setMountedStorm?.(0, 0);
    this.setSpellcastingRobes();
    this.ownerSpawnEpoch++;
    this.teleportsOnTheirWay.clear();
    delete storage['thornswoodTeleportArrival'];
    // Owner-native base/percentage bootstrap runs for each new character.
    // Let the front discard additions and overrides belonging to an old one.
    const front = (globalThis as any).Thornswood;
    front?.resetPlayerBase?.();
    this.raceMenuRequest++;
    this.raceMenuRequested = false;
    this.finishOwnerSpawn?.(false, replaced);
    this.finishOwnerSpawn = undefined;
    this.ownerSpawnReady = undefined;
    this.ownerInventory = undefined;
    this.ownerInventoryPending = undefined;
    this.ownerSpawnSettled = false;
    this.ownerOutfitIsReady = undefined;
    this.ownerOutfitWaiting = undefined;
    this.ownerSpawnTarget = undefined;
    delete storage['pcInv'];
    this.releaseOwnerInventory();
  }

  private setSpellcastingRobes(forms?: unknown[]): void {
    const setRobes = (this.sp as Sp & {
      setSpellcastingRobes?: (ids?: number[]) => void;
    }).setSpellcastingRobes;
    if (!setRobes || !forms) {
      setRobes?.();
      return;
    }

    // Use the client's slots so adding or reordering plugins doesn't change
    // which robe forms match the authoritative server list.
    const game = this.sp.Game;
    const plugins = new Map<string, { base: number, maxLocalId: number }>();
    for (let index = 0; index < game.getModCount(); ++index) {
      plugins.set(game.getModName(index).toLowerCase(),
        { base: index * 0x1000000, maxLocalId: 0xffffff });
    }
    for (let index = 0; index < game.getLightModCount(); ++index) {
      plugins.set(game.getLightModName(index).toLowerCase(),
        { base: 0xfe000000 + index * 0x1000, maxLocalId: 0xfff });
    }

    const formIds: number[] = [];
    for (const form of forms) {
      if (!Array.isArray(form) || form.length !== 2) continue;
      const [id, file] = form;
      const plugin = typeof file === 'string' ? plugins.get(file.toLowerCase()) : undefined;
      if (plugin && Number.isInteger(id) && id > 0 && id <= plugin.maxLocalId) {
        formIds.push(plugin.base + id);
      }
    }
    setRobes(formIds);
  }

  private recordOwnerOutfit(stage: string): void {
    try {
      const pc = Game.getPlayer();
      const summarize = (inv?: Inventory) => (inv?.entries || []).slice(0, 32).map(entry => ({
        baseId: entry.baseId, count: entry.count, worn: !!entry.worn, wornLeft: !!entry.wornLeft,
      }));
      // The one record of where the outfit check stands. Thornswood's own game
      // runs read it (thornswood-test.js); nothing writes it to a log.
      const actual = pc ? getInventory(pc) : undefined;
      const check = {
        at: Date.now(), stage, epoch: this.ownerSpawnEpoch,
        loaded: !!pc?.is3DLoaded(), race: pc?.getRace()?.getFormID() || 0,
        cell: pc?.getParentCell()?.getFormID() || 0,
        world: pc?.getWorldSpace()?.getFormID() || 0,
        pendingQueue: !!this.ownerInventoryPending,
        queueComplete: this.ownerInventoryPending ? this.ownerInventoryPending() : true,
        target: this.ownerSpawnTarget,
        position: pc ? [pc.getPositionX(), pc.getPositionY(), pc.getPositionZ()] : undefined,
        packEntries: this.ownerInventory?.entries.length ?? 0,
        gameEntries: actual?.entries.length ?? 0,
        waiting: this.ownerOutfitWaiting,
      };
      storage['ownerOutfitDiagnostic'] = JSON.stringify({
        version: 'native-outfit-v2', ...check,
        desired: summarize(this.ownerInventory), actual: summarize(actual),
      });
    } catch (e) { logError(this, 'Could not capture owner outfit', e); }
  }

  private onSetRaceMenuOpenMessage(event: ConnectionMessage<SetRaceMenuOpenMessage>): void {
    this.raceMenuRequested = event.message.open;
    const request = ++this.raceMenuRequest;
    if (!event.message.open) {
      if (this.ownerSpawnSettled && !this.ownerInventoryPending) { this.releaseOwnerInventory(); }
      return;
    }
    if (this.worldModel.playerCharacterFormIdx < 0) { return; }
    const epoch = this.ownerSpawnEpoch;
    const ready = this.ownerSpawnReady;
    if (!ready || !this.ownerOutfitIsReady) {
      logError(this, 'Creation has no owner readiness state; waiting for a fresh owner packet');
      return;
    }
    storage['ownerInventorySettling'] = true;
    once('update', async () => {
      if (ready && !await ready) { return; }
      await Utility.wait(0.3);
      for (let attempt = 0; attempt < 120; attempt++) {
        if (epoch !== this.ownerSpawnEpoch || request !== this.raceMenuRequest || !this.raceMenuRequested) { return; }
        try {
          // A newer authoritative inventory may arrive after initial settlement.
          if (this.ownerOutfitIsReady && this.ownerOutfitIsReady()) {
            if (!Ui.isMenuOpen('RaceSex Menu')) {
              unequipIronHelmet();
              this.recordOwnerOutfit('before-face-menu');
              Game.showRaceMenu();
            }
            this.releaseOwnerInventory();
            return;
          }
        } catch (e) {
          if (attempt === 0) { logError(this, 'Retrying menu outfit check after native failure', e); }
        }
        await Utility.wait(1);
      }
      logError(this, 'Menu outfit check did not settle; face menu stays closed');
      this.recordOwnerOutfit('menu-outfit-failed');
    });
  }

  /** Packet handlers end **/

  getWorldModel(): WorldModel {
    return this.worldModel;
  }

  getMyActorIndex(): number {
    return this.worldModel.playerCharacterFormIdx;
  }

  private onPlayerPosition(phase: PlayerPositionEventType): void {
    const pending = storage['thornswoodTeleportArrival'] as TeleportArrival | undefined;
    // Unset keys on SkyrimPlatform's storage proxy return functions.
    if (!pending || typeof pending !== 'object') return;
    if (phase === PlayerPositionEventType.PreCellTransition ||
        phase === PlayerPositionEventType.CellTransitionFinish) {
      pending.changing = phase === PlayerPositionEventType.PreCellTransition;
      pending.since = Date.now();
    }
  }

  // #1932, #8752. The newest local move for ordering incoming requests.
  // For an outgoing packet, check the exact sample it will carry first.
  getCarriedOutTeleportSeq(): number;
  getCarriedOutTeleportSeq(sample: Pick<Movement, 'worldOrCell' | 'pos'>, purpose?: 'fall'): number | undefined;
  getCarriedOutTeleportSeq(sample?: Pick<Movement, 'worldOrCell' | 'pos'>, purpose?: 'fall'): number | undefined {
    const target = storage['thornswoodTeleportArrival'] as TeleportArrival | undefined;
    if (sample && target && typeof target === 'object') {
      const now = Date.now();
      if (!sample.worldOrCell || Ui.isMenuOpen('Loading Menu') || !Game.getPlayer()?.is3DLoaded()) {
        target.since = now;
        return;
      }
      // An intermediate frame can already name the new world. Wait for the
      // finish event, but recover if a script reload lost it. The longest
      // transition recorded in #8752 took 14.47 s, including the load.
      const elapsed = now - target.since;
      if (target.changing && elapsed < 30000) return;
      const distance = sample.worldOrCell === target.worldOrCell
        ? Math.hypot(sample.pos[0] - target.pos[0], sample.pos[1] - target.pos[1],
          sample.pos[2] - target.pos[2]) : Infinity;
      // Allow a rejected native move to receive the server's correction.
      // Only movement may request that correction. A fall cannot use a
      // timeout as evidence that the actor reached the destination (#8899).
      // All 540 recorded transitions began within 71 ms of native return.
      if (!(distance < 256) && (purpose === 'fall' || elapsed < 1000)) return;
      // A correction request can be sent before a late landing from the old
      // cell arrives. Preserve the target until a move the server can accept
      // (under one cell width or the server's explicit recovery receipt).
      if (distance < 4096) delete storage['thornswoodTeleportArrival'];
    }
    const value = storage[carriedOutTeleportSeqKey];
    return typeof value === "number" ? value : 0;
  }

  getMyRemoteRefrId(): number {
    return this.worldModel.playerCharacterRefrId;
  }

  getIdManager() {
    return this.idManager_;
  }

  private get worldModel(): WorldModel {
    if (typeof storage["worldModel"] === "function") {
      storage["worldModel"] = { forms: [], playerCharacterFormIdx: -1, playerCharacterRefrId: 0 };
    }
    return storage["worldModel"] as WorldModel;
  }

  private get idManager_(): IdManager {
    if (typeof storage["idManager"] === "function") {
      // Note: full IdManager object preserved across hot-reloads, including methods.
      storage["idManager"] = new IdManager();
    }
    return storage["idManager"] as IdManager;
  }

  private trackPlaced(refrId: number, idx: number, props?: CreateActorMessageAdditionalProps): PlacedFlags {
    const flags = {
      idx, loading: false, harvested: !!props?.isHarvested,
      // #495. The server sends isDisabled. Older servers can send disabled.
      disabled: !!(props?.isDisabled || props?.disabled),
    };
    this.masterRefFlags.set(refrId, flags);
    this.placedByIdx.set(idx, refrId);
    return flags;
  }

  private forgetPlaced(refrId: number): void {
    const old = this.masterRefFlags.get(refrId);
    if (!old) return;
    this.masterRefFlags.delete(refrId);
    this.placedByIdx.delete(old.idx);
  }

  private onceLoad(
    refrId: number,
    flags: PlacedFlags,
    callback: (refr: ObjectReference) => void,
    maxAttempts: number = 120,
  ) {
    flags.loading = true;
    once('update', () => {
      if (this.masterRefFlags.get(refrId) !== flags) return;
      const refr = ObjectReference.from(Game.getFormEx(refrId));
      if (refr) {
        flags.loading = false;
        if (refr.isDeleted()) {
          this.forgetPlaced(refrId);
          return;
        }
        callback(refr);
      } else {
        maxAttempts--;
        if (maxAttempts > 0) {
          once('update', () => this.onceLoad(refrId, flags, callback, maxAttempts));
        } else {
          flags.loading = false;
          logError(this, 'Failed to load object reference ' + refrId.toString(16));
        }
      }
    });
  };

  private skipFormViewCreation(
    msg: UpdatePropertyMessage | CreateActorMessage,
  ) {
    // Optimization added in #1186, however it doesn't work for doors for some reason
    return msg.refrId && msg.refrId < 0xff000000 && msg.baseRecordType !== 'DOOR';
  };

  private extractUpdatePropertyMessageData(updatePropertyMessage: UpdatePropertyMessage) {
    let msgData: unknown = updatePropertyMessage.data;

    if (updatePropertyMessage.dataDump !== undefined) {
      try {
        msgData = JSON.parse(updatePropertyMessage.dataDump);
      } catch (e) {
        if (e instanceof SyntaxError) {
          logError(this, 'extractUpdatePropertyMessageData - Failed to parse dataDump', updatePropertyMessage.dataDump);
          return;
        } else {
          throw e;
        }
      }
    }

    return msgData;
  }

  private onSpellCastMessage(event: ConnectionMessage<SpellCastMessage>): void {
    const msg = event.message;

    once('update', () => {
      // THORNSWOOD (Thornswood #10536). Without animation variables it is the
      // server's own, by an NPC it runs, and names everybody by the server's
      // ids. castSpellImmediate aims it at this game's copy of the target.
      const isServersCast = msg.data.actorAnimationVariables.booleans.length === 0 &&
        msg.data.actorAnimationVariables.floats.length === 0 &&
        msg.data.actorAnimationVariables.integers.length === 0;
      const toLocalId = (id: number) => isServersCast
        ? serverIdToLocalId(id, this.getMyRemoteRefrId()) : remoteIdToLocalId(id);

      const ac = Actor.from(Game.getFormEx(toLocalId(msg.data.caster)));
      if (!ac) {
        return;
      }

      const actorAnimationVariables: ActorAnimationVariables = {
        booleans: new Uint8Array(msg.data.actorAnimationVariables.booleans),
        floats: new Uint8Array(msg.data.actorAnimationVariables.floats),
        integers: new Uint8Array(msg.data.actorAnimationVariables.integers)
      };

      if (msg.data.interruptCast) {
        interruptCast(ac.getFormID(), msg.data.castingSource, actorAnimationVariables);
        return;
      }

      // The server has already checked this spell. Equipment can change
      // before the receiving client plays the cast.
      const spellId = msg.data.spell;
      if (!Number.isInteger(spellId) || spellId <= 0 || spellId >= 0xff000000 ||
          !Number.isInteger(msg.data.castingSource) ||
          msg.data.castingSource < SpellType.Left || msg.data.castingSource > SpellType.Instant) {
        return;
      }
      const form = Game.getFormEx(spellId);
      // THORNSWOOD PATCH (Thornswood #9590): a staff casts its enchantment.
      const spell = this.sp.Spell.from(form) || this.sp.Scroll.from(form) || this.sp.Enchantment.from(form);
      if (spell) {
        // THORNSWOOD PATCH (Thornswood #2848): the server's answer for how
        // long this cast's effects hold, on the actors this machine runs. Its
        // eighth argument is not in the npm typings this client builds
        // against, hence the cast.
        const durationMult = typeof msg.data.durationMult === 'number' ? msg.data.durationMult : 1;
        (castSpellImmediate as any)(ac.getFormID(), msg.data.castingSource, spell.getFormID(), toLocalId(msg.data.target),
          msg.data.aimAngle, msg.data.aimHeading, actorAnimationVariables, durationMult);
      }
    });
  }

  private onUpdateAnimVariablesMessage(event: ConnectionMessage<UpdateAnimVariablesMessage>): void {
    const msg = event.message;

    once('update', () => {
      const ac = Actor.from(Game.getFormEx(remoteIdToLocalId(msg.data.actorRemoteId)));
      if (!ac) {
        return;
      }

      const actorAnimationVariables: ActorAnimationVariables = {
        booleans: new Uint8Array(msg.data.actorAnimationVariables.booleans),
        floats: new Uint8Array(msg.data.actorAnimationVariables.floats),
        integers: new Uint8Array(msg.data.actorAnimationVariables.integers)
      };

      const isApplyed = applyAnimationVariablesToActor(ac.getFormID(), actorAnimationVariables);

      if (!isApplyed) {
        logError(this, 'Failed apply AnimationVariables to actor with id: ' + ac.getFormID().toString(16));
      }
    });
  }

  private numSetInventory = 0;
  // THORNSWOOD PATCH (Thornswood #2328): what the server last said of each
  // master file reference's harvested and disabled flags, by form id.
  private masterRefFlags = new Map<number, PlacedFlags>();
  private placedByIdx = new Map<number, number>();
  private teleportsOnTheirWay = new Map<number, { msg: TeleportMessage | TeleportMessage2, form: FormModel | undefined }>();
  private ownerSpawnEpoch = 0;
  private ownerSpawnReady?: Promise<boolean>;
  private finishOwnerSpawn?: (ready: boolean, replaced?: boolean) => void;
  private ownerInventory?: Inventory;
  private ownerInventoryPending?: () => boolean;
  private ownerUseSpawnEquipment = false;
  private ownerSpawnSettled = false;
  private ownerOutfitIsReady?: () => boolean;
  // THORNSWOOD PATCH (Thornswood #7628): what the outfit check last said it
  // was waiting for, for its records.
  private ownerOutfitWaiting?: Record<string, unknown>;
  private ownerSpawnTarget?: CreateActorMessage['transform'];
  private raceMenuRequested = false;
  private raceMenuRequest = 0;
}
