import { ContainerChangedEvent, SoulGem } from "skyrimPlatform";
import { MsgType } from "../../messages";
import { Entry, getInventory, ownRemovals } from "../../sync/inventory";
import { ConnectionMessage } from "../events/connectionMessage";
import { WeaponChargeMessage } from "../messages/weaponChargeMessage";
import { ClientListener, CombinedController, Sp } from "./clientListener";

interface ChargedWeapon {
  entry: Entry;
  charge: number; // Infinity for a full one
}

interface Pack {
  weapons: ChargedWeapon[];
  // Filled gems, by "gem's base id:soul in it"
  gems: Map<string, number>;
}

/*
  THORNSWOOD (Thornswood #10528). The charge of this person's enchanted weapons.

  The server lands every blow and counts what each takes off a weapon's charge.
  It says what the weapon in the hand has left, and that is set here where the
  weapon lies: on the weapon, and on the value the game reads while it is worn.

  A filled soul gem is used on a weapon in the game's own inventory menu. No
  event says so, so the pack is read when the menu opens, and a gem that went (or
  a star that was emptied) while a weapon there gained charge is told to the
  server, which spends the gem. A gem dropped, stored or taken by the server
  is only counted out.
*/
export class WeaponChargeService extends ClientListener {
  private before: Pack | undefined;

  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.emitter.on("weaponChargeMessage", (e) => this.onWeaponChargeMessage(e));
    this.controller.on("containerChanged", (e) => this.onContainerChanged(e));
    this.controller.on("menuOpen", (e) => {
      if (e.name === "InventoryMenu") { this.before = this.readPack(); }
    });
    this.controller.on("menuClose", (e) => {
      if (e.name === "InventoryMenu") {
        this.tellRefills();
        this.before = undefined;
      }
    });
  }

  private onWeaponChargeMessage(event: ConnectionMessage<WeaponChargeMessage>): void {
    const { weaponId, isLeft, charge } = event.message;
    this.controller.once("update", () => {
      const player = this.sp.Game.getPlayer();
      if (!player) {
        return;
      }
      this.sp.setWornCharge(weaponId, isLeft, charge);
      const value = isLeft ? "LeftItemCharge" : "RightItemCharge";
      const apart = charge - player.getActorValue(value);
      if (apart > 0) {
        player.restoreActorValue(value, apart);
      } else if (apart < 0) {
        player.damageActorValue(value, -apart);
      }
    });
  }

  private onContainerChanged(e: ContainerChangedEvent): void {
    const gem = this.before && e.baseObj && SoulGem.from(e.baseObj);
    if (!this.before || !gem) {
      return;
    }
    const usedUp = e.oldContainer && e.oldContainer.getFormID() === 0x14 &&
      !e.newContainer && !e.reference &&
      e.numItems - ownRemovals(gem.getFormID(), e.numItems) > 0;
    if (usedUp) {
      this.tellRefills();
      return;
    }
    const now = this.readPack();
    if (now) {
      this.before.gems = now.gems;
    }
  }

  // Each filled gem the pack lost since it was last read, on the weapon that
  // gained charge. Used one after the other on two weapons before this ran,
  // they are told in that order; the server says what each weapon has.
  private tellRefills(): void {
    const before = this.before;
    const now = before && this.readPack();
    if (!before || !now) {
      return;
    }
    const spent: { gemId: number, soul: number }[] = [];
    before.gems.forEach((count, key) => {
      const [gemId, soul] = key.split(":").map(Number);
      for (let i = count - (now.gems.get(key) || 0); i > 0; --i) {
        spent.push({ gemId, soul });
      }
    });
    const filled = this.filledSince(before.weapons, now.weapons);
    if (!spent.length || !filled.length) {
      return;
    }
    this.before = now;
    spent.forEach(({ gemId, soul }, i) => {
      const { entry, charge } = filled[Math.min(i, filled.length - 1)];
      this.controller.emitter.emit("sendMessage", {
        message: {
          t: MsgType.RefillWeapon,
          gemId,
          soul,
          weaponId: entry.baseId,
          enchantmentId: entry.enchantmentId || 0,
          isWorn: !!(entry.worn || entry.wornLeft),
          isLeft: !!entry.wornLeft,
          chargeBefore: isFinite(charge) ? charge : undefined,
        },
        reliability: "reliable",
      });
    });
  }

  // The weapons with more charge than they had, each with what it had. Two of a
  // kind are told apart by their charge alone, whichever is in the hand.
  private filledSince(before: ChargedWeapon[], now: ChargedWeapon[]): ChargedWeapon[] {
    const kindOf = (w: ChargedWeapon) => `${w.entry.baseId}:${w.entry.enchantmentId || 0}`;
    const res: ChargedWeapon[] = [];
    new Set(now.map(kindOf)).forEach((kind) => {
      const had = before.filter((w) => kindOf(w) === kind);
      const has = now.filter((w) => kindOf(w) === kind);
      // What is unchanged goes first, so what is left over changed.
      for (const w of had.slice()) {
        const same = has.findIndex((x) => x.charge === w.charge);
        if (same >= 0) {
          has.splice(same, 1);
          had.splice(had.indexOf(w), 1);
        }
      }
      had.sort((a, b) => a.charge - b.charge);
      has.sort((a, b) => a.charge - b.charge);
      has.forEach((w, i) => {
        if (had[i] && w.charge > had[i].charge) {
          res.push({ entry: w.entry, charge: had[i].charge });
        }
      });
    });
    return res;
  }

  private readPack(): Pack | undefined {
    const player = this.sp.Game.getPlayer();
    if (!player) {
      return undefined;
    }
    const pack: Pack = { weapons: [], gems: new Map<string, number>() };
    for (const entry of getInventory(player).entries) {
      const form = this.sp.Game.getFormEx(entry.baseId);
      const gem = SoulGem.from(form);
      if (gem) {
        const soul = entry.soul || gem.getSoulSize();
        const key = `${entry.baseId}:${soul}`;
        if (soul > 0) {
          pack.gems.set(key, (pack.gems.get(key) || 0) + entry.count);
        }
        continue;
      }
      const most = entry.enchantmentId
        ? entry.maxCharge : this.sp.Weapon.from(form)?.getEnchantmentValue();
      if (!most) {
        continue;
      }
      let charge = entry.chargePercent ?? most;
      if (entry.worn || entry.wornLeft) {
        // The game counts a worn weapon's charge in this value, and may write
        // it on the weapon only when it is put away.
        const live = player.getActorValue(entry.wornLeft ? "LeftItemCharge" : "RightItemCharge");
        charge = entry.chargePercent === undefined ? live : Math.max(charge, live);
      }
      for (let i = 0; i < entry.count; ++i) {
        pack.weapons.push({ entry, charge: charge >= most ? Infinity : charge });
      }
    }
    return pack;
  }
}
