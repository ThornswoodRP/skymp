import {
  Actor,
  Ammo,
  Game,
  ObjectReference,
  Spell,
  Ui,
  Weapon,
  setInventory,
} from 'skyrimPlatform';

import { Entry, Inventory, getInventory } from './inventory';

export const enum SpellType {
  Left,
  Right,
  Voice,
  Instant,
}

export const getEquipedSpell = (
  refr: ObjectReference,
  spellType: SpellType,
): number => {
  const actor = Actor.from(refr);

  if (!actor) {
    return 0;
  }

  switch (spellType) {
    case SpellType.Left: {
      const spell = actor.getEquippedSpell(SpellType.Left);
      return spell ? spell.getFormID() : 0;
    }
    case SpellType.Right: {
      const spell = actor.getEquippedSpell(SpellType.Right);
      return spell ? spell.getFormID() : 0;
    }
    case SpellType.Voice: {
      const spell = actor.getEquippedSpell(SpellType.Voice);
      return spell ? spell.getFormID() : 0;
    }
    case SpellType.Instant: {
      const spell = actor.getEquippedSpell(SpellType.Instant);
      return spell ? spell.getFormID() : 0;
    }
    default: {
      return 0;
    }
  }
};

export interface Equipment {
  inv: Inventory;
  leftSpell?: number;
  rightSpell?: number;
  voiceSpell?: number;
  instantSpell?: number;
  numChanges: number;
}

const filterWorn = (inv: Inventory): Inventory => {
  return { entries: inv.entries.filter((x) => x.worn || x.wornLeft) };
};

const removeUnnecessaryExtra = (inv: Inventory, ignoreAmmo: boolean): Inventory => {
  return {
    entries: inv.entries.map((x) => {
      const r: Entry = JSON.parse(JSON.stringify(x));
      // Thornswood #10528: how much somebody else's weapon has left is not this
      // game's to know. Their copy is full.
      if (!ignoreAmmo) {
        delete r.chargePercent;
      }
      if (ignoreAmmo) {
        r.count = Ammo.from(Game.getFormEx(x.baseId)) ? r.count : 1;
      } else {
        r.count = Ammo.from(Game.getFormEx(x.baseId)) ? 1000 : 1;
      }
      delete r.name;
      // Thornswood #9080: what is worn says nothing of whose it was. The
      // stolen mark is the pack's, and the server keeps it there.
      delete r.owner;
      // Thornswood #10529: the server lands the poison on somebody else's
      // blade. Their copy here would poison this person a second time.
      if (!ignoreAmmo) {
        delete r.poisonId;
        delete r.poisonCount;
        delete r.madePoison;
      }
      return r;
    }),
  };
};

export const getEquipment = (ac: Actor, numChanges: number): Equipment => {
  /*
    THORNSWOOD PATCH. Nothing with a count of zero or less goes over the wire.

    getInventory is sumInventories over the base container and the changes on
    top of it, and sumInventories makes a count negative on purpose when an
    entry is in one side and not the other. Correct for a diff, meaningless as
    a statement of what somebody is carrying, and it happens the moment you
    drop or store something the base container has.

    The server's Inventory::Entry count is unsigned, so one negative number
    kills the whole message:

      failed to call custom Serialize for type struct Equipment: failed to get
      key 'inv': ... Entry: failed to get key 'count': NUMBER_OUT_OF_RANGE

    The server then never hears about that pack again. It keeps the last
    inventory it managed to read, which is the starter kit, and hands it back
    every session.
  */
  const inv = getInventory(ac, true);
  const clean = {
    entries: (inv?.entries ?? []).filter(
      (e) => e && typeof e.count === 'number' && isFinite(e.count) && e.count > 0),
  };

  return {
    inv: clean,
    leftSpell: getEquipedSpell(ac, SpellType.Left),
    rightSpell: getEquipedSpell(ac, SpellType.Right),
    voiceSpell: getEquipedSpell(ac, SpellType.Voice),
    instantSpell: getEquipedSpell(ac, SpellType.Instant),
    numChanges,
  };
};

export const syncSpellEquipment = (
  ac: Actor,
  spellBaseId: number | undefined,
  spellType: SpellType,
) => {
  if (spellBaseId !== undefined && spellBaseId > 0) {
    ac.equipSpell(Spell.from(Game.getFormEx(spellBaseId)), spellType);
  } else {
    const equipedSpell = ac.getEquippedSpell(spellType);

    if (equipedSpell) {
      ac.unequipSpell(equipedSpell, spellType);
    }
  }
};

export const applyEquipment = (ac: Actor, eq: Equipment): boolean => {
  ac.removeAllItems(null, false, true);

  ac.unequipAll();

  ac.removeAllItems(null, false, true);

  const newInventory = removeUnnecessaryExtra(filterWorn(eq.inv), ac.getFormID() === 0x14);

  setInventory(ac.getFormID(), newInventory);

  syncSpellEquipment(ac, eq.leftSpell, SpellType.Left);
  syncSpellEquipment(ac, eq.rightSpell, SpellType.Right);
  syncSpellEquipment(ac, eq.voiceSpell, SpellType.Voice);
  syncSpellEquipment(ac, eq.instantSpell, SpellType.Instant);

  return true;
};

/*
  THORNSWOOD (Thornswood #10536). What changes in a server NPC's hands as it
  goes from its dagger to a spell, and nothing else. applyEquipment takes
  everything off and puts it on again, so a mage stood there undressed for a
  moment each time it changed spells. False when more than the hands changed,
  or a weapon comes back that is more than its record (tempered, enchanted):
  that takes applyEquipment.
*/
export const applyHands = (ac: Actor, was: Equipment | undefined, now: Equipment): boolean => {
  if (!was) {
    return false;
  }
  const worn = (eq: Equipment) => filterWorn(eq.inv).entries;
  const key = (e: Entry) => JSON.stringify(removeUnnecessaryExtra({ entries: [e] }, false).entries[0]);
  const wasKeys = worn(was).map(key);
  const nowKeys = worn(now).map(key);
  const off = worn(was).filter((e) => nowKeys.indexOf(key(e)) === -1);
  const on = worn(now).filter((e) => wasKeys.indexOf(key(e)) === -1);
  const spells = [
    [was.leftSpell, now.leftSpell, SpellType.Left],
    [was.rightSpell, now.rightSpell, SpellType.Right],
  ].filter(([before, after]) => (before || 0) !== (after || 0));
  if ((!off.length && !on.length && !spells.length) ||
      (was.voiceSpell || 0) !== (now.voiceSpell || 0) || (was.instantSpell || 0) !== (now.instantSpell || 0)) {
    return false;
  }
  const plain = ['baseId', 'count', 'worn', 'wornLeft'];
  if (![...off, ...on].every((e) => Weapon.from(Game.getFormEx(e.baseId))) ||
      !on.every((e) => Object.keys(e).every((name) =>
        plain.indexOf(name) !== -1 || (e as unknown as Record<string, unknown>)[name] === undefined))) {
    return false;
  }

  off.forEach((e) => ac.removeItem(Game.getFormEx(e.baseId), 1, true, null));
  spells.filter(([, after]) => !after).forEach(([, , hand]) => syncSpellEquipment(ac, 0, hand as SpellType));
  on.forEach((e) => {
    const weapon = Game.getFormEx(e.baseId);
    ac.addItem(weapon, 1, true);
    ac.equipItemEx(weapon, e.wornLeft ? 2 : 1, false, false);
  });
  spells.filter(([, after]) => after).forEach(([, after, hand]) => syncSpellEquipment(ac, after, hand as SpellType));
  return true;
};

// THORNSWOOD #6746 measurement. What an outfit wears, for one log line: the
// base ids in hex, an L after a left-hand one, then the spells by hand. The
// owner's send, the server's store and each viewer's apply print it the same
// way, so the three lines of one change can be laid side by side.
export const wornList = (eq: Equipment | undefined): string => {
  if (!eq) {
    return '[none]';
  }
  const ids = (eq.inv?.entries ?? [])
    .filter((e) => e.worn || e.wornLeft)
    .map((e) => e.baseId.toString(16) + (e.wornLeft ? 'L' : ''));
  let res = '[' + ids.join(',') + ']';
  const spells: [string, number | undefined][] = [
    ['left', eq.leftSpell], ['right', eq.rightSpell],
    ['voice', eq.voiceSpell], ['instant', eq.instantSpell],
  ];
  for (const [hand, spell] of spells) {
    if (spell) {
      res += ` ${hand}=${spell.toString(16)}`;
    }
  }
  return res;
};

export const isBadMenuShown = (): boolean => {
  return (
    Ui.isMenuOpen('InventoryMenu') ||
    Ui.isMenuOpen('FavoritesMenu') ||
    Ui.isMenuOpen('MagicMenu') ||
    Ui.isMenuOpen('ContainerMenu') ||
    Ui.isMenuOpen('Crafting Menu') // Actually I don't think it causes crashes
  );
};
