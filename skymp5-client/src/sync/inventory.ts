import {
  getActiveBoundItems,
  getExtraContainerChanges,
  getContainer,
  BaseExtraList,
  ExtraHealth,
  ObjectReference,
  TESModPlatform,
  Game,
  storage,
  ExtraCount,
  ExtraEnchantment,
  ExtraPoison,
  ExtraSoul,
  ExtraTextDisplayData,
  ExtraCharge,
  ExtraData,
  Enchantment,
  Potion,
  Actor,
  Ammo,
  printConsole,
  ActorBase,
  FormType,
  Form,
  renameInventoryItems,
  removeInventoryItems,
  createMadePotion,
  createMadeEnchantment,
  Weapon,
} from "skyrimPlatform";

/*
  THORNSWOOD PATCH (Thornswood #1649). A brewed bottle, kept as what it is.

  A potion brewed at a lab is a form the brewing game made while it ran,
  above 0xff000000, so its id means nothing to the next session or to any
  other client. The server keeps it by its contents instead (Inventory::Made
  in the fork's server) under an id worked out from them, in the top half of
  the runtime range (0xff800000 and up), and sends it as an entry carrying
  `made`. ensureMadePotion builds a potion with exactly that id here
  (createMadePotion), so the bottle in the game, and everything this client
  sends about it afterwards (drinking it, putting it in a chest), carry the
  server's id.
*/
export interface MadeEffect {
  effectId: number; // the magic effect record (MGEF), a global form id
  magnitude: number;
  area: number;
  duration: number;
}

export interface Made {
  name: string;
  poison: boolean;
  effects: MadeEffect[];
}

/*
  THORNSWOOD PATCH (Thornswood #4513). A made enchantment, kept as what it is.

  An enchantment put on a piece at an arcane enchanter is a form the
  enchanting game made while it ran, like a brewed bottle, so its id means
  nothing to the next session. The server keeps it by its contents
  (Inventory::MadeEnchantment) and names it in the entry's enchantmentId by an
  id worked out from them, in the same made range. ensureMadeEnchantment
  builds an enchantment with exactly that id here (createMadeEnchantment)
  before the piece is added with it.
*/
export interface MadeEnchantment {
  weapon: boolean;
  effects: MadeEffect[];
}

export interface Extra {
  made?: Made;
  madeEnchantment?: MadeEnchantment;
  // Thornswood #10529: what is in the poison on the blade when somebody brewed
  // it. poisonId is worked out from it, so two of one poisonId are the same.
  madePoison?: Made;
  health?: number;
  enchantmentId?: number;
  maxCharge?: number;
  removeEnchantmentOnUnequip?: boolean;
  // Thornswood #10528: the charge a weapon has left, in points for all its
  // name. Absent is a full one, 0 an empty one.
  chargePercent?: number;
  name?: string;
  soul?: 0 | 1 | 2 | 3 | 4 | 5;
  poisonId?: number;
  poisonCount?: number;
  worn?: boolean;
  wornLeft?: boolean;
  // Thornswood #9080: who the item was taken from, when it is stolen. The
  // server names them (an NPC or a faction of the load order, or a person's
  // character); the game's mark names a form of its own for a person, so the
  // two sides are compared by whether there is a mark, never by its id.
  owner?: number;
}

export interface BasicEntry {
  baseId: number;
  count: number;
}

export type Entry = BasicEntry & Extra;

export interface Inventory {
  entries: Entry[];
}

/*
  THORNSWOOD PATCH (Thornswood #2146). A health is compared as the game's
  reading of it, on both sides.

  extractExtraData reads the game's ExtraHealth to a tenth and leaves 1 out,
  so a fine piece reads 1.1. The server keeps health as a float
  (Inventory::ExtraData in Inventory.h) and the client gets it through
  nlohmann::json, which writes a float as the double it widens to: 1.1 goes
  out as 1.100000023841858, 1.2 as 1.2000000476837158 (measured with
  nlohmann 3.11.3, 22 Oct). The two were compared with ===, so whenever the
  server held a tempered piece, it never equalled the same piece in the
  game. Every pass took it away and added it again, the add announced
  itself, and the next pass found the same difference.

  So both sides go through healthOf, the one reading, before they are
  compared. What is sent to the game is still the server's own number.
*/
const healthOf = (e: Entry): number | undefined => {
  if (typeof e.health !== "number") {
    return undefined;
  }
  const tenths = Math.round(e.health * 10) / 10;
  // TESModPlatform::AddItemEx writes no ExtraHealth for 1, so 1 is none
  return tenths === 1 ? undefined : tenths;
};

/*
  THORNSWOOD PATCH (Thornswood #1651). What the game adds to a name, and only
  that.

  The game writes a tempered piece's level on the end of its name when it
  draws it: ExtraTextDisplayData keeps the name it was given and its length
  (customNameLength in CommonLib), and GetDisplayName adds " (Fine)" up to
  " (Legendary)" (the sHealthDataPrefixWeap and sHealthDataPrefixArmo game
  settings) for the piece's health. So "loxsword" reads back as "loxsword
  (Legendary)", and a piece with no name of its own as "Iron Sword (Fine)".
  A piece that is not tempered has a health of 1, which extractExtraData
  leaves out, and gets nothing added.

  This used to drop any trailing "(...)" from both names before comparing.
  That made "Iron Sword (85%)" equal to "Iron Sword (84%)" and to a plain
  "Iron Sword", so a piece the server renamed (a Thornswood piece carries its
  condition on its name) never reached the game: getDiff found no difference
  and applyInventory added nothing until the next login. Now a name equals
  another exactly, or, on a tempered piece, with one level added to it.
*/
const isTempered = (e: Entry): boolean => (healthOf(e) ?? 1) > 1;

// named is plain with the game's " (...)" level on the end
const hasLevelAdded = (named: string, plain: string): boolean =>
  named.length > plain.length &&
  named.substring(0, plain.length) === plain &&
  // Durability is an item name, including on a tempered piece. It is never
  // the display level the game appended to that name.
  !/^ \(\d+%\)$/.test(named.substring(plain.length)) &&
  /^ \([^()]+\)$/.test(named.substring(plain.length));

// 'aaaaaaaaaaaaaaaa' => 'aaa...'
export const cropName = (s?: string): string => {
  if (!s) {
    return s as string;
  }

  const max = 128;
  return s.length >= max
    ? s
      .split("")
      .filter((x, i) => i < max)
      .join("")
      .concat("...")
    : s;
};

const namesEqual = (a: Entry, b: Entry): boolean => {
  let aStr = a.name || "";
  let bStr = b.name || "";
  if (cropName(aStr) === cropName(bStr)) {
    return true;
  }

  // No name is the base's own name: applyInventory writes the form's name
  // on a piece the server sends without one.
  if (a.baseId === b.baseId && (!aStr || !bStr)) {
    const form = Game.getFormEx(a.baseId);
    const formName = form ? form.getName() : "";
    if (formName) {
      aStr = aStr || formName;
      bStr = bStr || formName;
      if (cropName(aStr) === cropName(bStr)) {
        return true;
      }
    }
  }

  if (isTempered(a) || isTempered(b)) {
    return hasLevelAdded(aStr, bStr) || hasLevelAdded(bStr, aStr);
  }

  return false;
};

const madeEqual = (a?: Made, b?: Made): boolean =>
  (!a && !b) || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));

const madeEnchantmentEqual = (a?: MadeEnchantment, b?: MadeEnchantment): boolean =>
  (!a && !b) || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));

/*
  THORNSWOOD (Thornswood #10528). The charge a weapon has left tells two pieces
  apart in one pack, so moving the used one moves the used one. Between the
  server's pack and the game's it is no difference (ignoreCharge): the server
  counts it, the game takes its own cost off at every blow it sees, and
  WeaponChargeService sets the weapon in the hand to the server's count where it
  lies. As a difference it would take the sword off the body and add it again
  after a blow.
*/
const extrasEqual = (a: Entry, b: Entry, ignoreWorn = false, ignoreCharge = false) => {
  return (
    madeEqual(a.made, b.made) &&
    madeEnchantmentEqual(a.madeEnchantment, b.madeEnchantment) &&
    healthOf(a) === healthOf(b) &&
    a.enchantmentId === b.enchantmentId &&
    a.maxCharge === b.maxCharge &&
    !!a.removeEnchantmentOnUnequip === !!b.removeEnchantmentOnUnequip &&
    (ignoreCharge || (a.chargePercent ?? undefined) === (b.chargePercent ?? undefined)) &&
    namesEqual(a, b) &&
    a.soul === b.soul &&
    a.poisonId === b.poisonId &&
    a.poisonCount === b.poisonCount &&
    !!a.owner === !!b.owner &&
    ((!!a.worn === !!b.worn && !!a.wornLeft === !!b.wornLeft) || ignoreWorn)
  );
};

export const inventoryEntriesEqual = (a: Entry, b: Entry, ignoreWorn = false, ignoreCharge = false): boolean =>
  a.baseId === b.baseId && extrasEqual(a, b, ignoreWorn, ignoreCharge);

// Thornswood #1651. The same piece under another name: what a rename by the
// server leaves behind.
export const inventoryEntriesEqualExceptName = (a: Entry, b: Entry, ignoreWorn = false, ignoreCharge = false): boolean =>
  a.baseId === b.baseId &&
  extrasEqual({ ...a, name: undefined }, { ...b, name: undefined }, ignoreWorn, ignoreCharge);

export const hasExtras = (e: Entry): boolean => {
  return !extrasEqual(e, { baseId: 0, count: 0 });
};

// What this session built under which id (Thornswood #1649). In storage, so
// a hot reload of the client keeps it, as the game keeps the forms.
const madePotions = (): Map<number, Made> => {
  if (!storage) {
    return new Map<number, Made>();
  }
  if (!(storage["thornswoodMadePotions"] instanceof Map)) {
    storage["thornswoodMadePotions"] = new Map<number, Made>();
  }
  return storage["thornswoodMadePotions"] as Map<number, Made>;
};

const kRuntimeFirst = 0xff000000;
const kMadeIdFirst = 0xff800000;

// Thornswood #1649. What is in a bottle the game brewed this session, read
// off the form, for the craft message (craftService.ts). Nothing for a form
// that is not a runtime potion, or one already built from the server's
// description (that one is the server's already).
export const readMadePotion = (form: Form | null): Made | undefined => {
  const potion = Potion.from(form);
  if (!form || !potion) {
    return undefined;
  }
  const id = form.getFormID();
  if (id < kRuntimeFirst || madePotions().has(id)) {
    return undefined;
  }
  const effects: MadeEffect[] = [];
  const n = potion.getNumEffects();
  for (let i = 0; i < n; ++i) {
    const mgef = potion.getNthEffectMagicEffect(i);
    if (!mgef) {
      return undefined;
    }
    effects.push({
      effectId: mgef.getFormID(),
      magnitude: Math.round(potion.getNthEffectMagnitude(i) * 100) / 100,
      area: Math.round(potion.getNthEffectArea(i)),
      duration: Math.round(potion.getNthEffectDuration(i)),
    });
  }
  if (!effects.length) {
    return undefined;
  }
  return { name: form.getName(), poison: potion.isPoison(), effects };
};

// Thornswood #1649. Makes sure this session has the server's bottle `id`,
// building it from `made` the first time it is seen. False when it cannot:
// an id outside the made range, a Skyrim Platform without createMadePotion,
// or another form already under that id (two contents whose ids collide,
// which the id's 23 bits make rare; the second is then left out and logged,
// and the first stays right).
export const ensureMadePotion = (id: number, made: Made): boolean => {
  const built = madePotions();
  const had = built.get(id);
  if (had) {
    if (!madeEqual(had, made)) {
      printConsole(`Made potion ${id.toString(16)} is already another brew in this session`);
      return false;
    }
    return true;
  }
  if (id < kMadeIdFirst || typeof createMadePotion !== "function") {
    printConsole(`Unable to build made potion ${id.toString(16)}`);
    return false;
  }
  const ok = createMadePotion(
    id,
    made.name || "",
    !!made.poison,
    made.effects.map((e) => e.effectId),
    made.effects.map((e) => e.magnitude),
    made.effects.map((e) => e.area),
    made.effects.map((e) => e.duration),
  );
  if (!ok) {
    printConsole(`createMadePotion failed for ${id.toString(16)}`);
    return false;
  }
  built.set(id, JSON.parse(JSON.stringify(made)));
  return true;
};

// What this session built under which id (Thornswood #4513), as
// madePotions keeps bottles.
const madeEnchantments = (): Map<number, MadeEnchantment> => {
  if (!storage) {
    return new Map<number, MadeEnchantment>();
  }
  if (!(storage["thornswoodMadeEnchantments"] instanceof Map)) {
    storage["thornswoodMadeEnchantments"] = new Map<number, MadeEnchantment>();
  }
  return storage["thornswoodMadeEnchantments"] as Map<number, MadeEnchantment>;
};

export interface ReadEnchantment {
  enchantment: MadeEnchantment;
  maxCharge: number;
}

// Thornswood #4513. The enchantment the game put on a piece of baseId in
// refr's pack this session, read off the enchantment's form, for the craft
// message (craftService.ts), with the charge the piece holds at most.
// Nothing when no unit of the piece carries an enchantment this session made
// (one above 0xff000000 that was not built from the server's description),
// or when one of its effects cannot be read.
export const readMadeEnchantment = (refr: ObjectReference, baseId: number): ReadEnchantment | undefined => {
  const weapon = !!Weapon.from(Game.getFormEx(baseId));
  const built = madeEnchantments();
  let found: ReadEnchantment | undefined;
  (getExtraContainerChanges(refr.getFormID()) || []).forEach((changesEntry) => {
    if (found || changesEntry.baseId !== baseId) {
      return;
    }
    (changesEntry.extendDataList || []).forEach((extraList) => {
      if (found || !extraList) {
        return;
      }
      const e: Entry = { baseId, count: 1 };
      extractExtraData(refr, extraList, e);
      const id = e.enchantmentId;
      if (!id || id < kRuntimeFirst || built.has(id)) {
        return;
      }
      const enchantment = Enchantment.from(Game.getFormEx(id));
      if (!enchantment) {
        return;
      }
      const effects: MadeEffect[] = [];
      const n = enchantment.getNumEffects();
      for (let i = 0; i < n; ++i) {
        const mgef = enchantment.getNthEffectMagicEffect(i);
        if (!mgef) {
          return;
        }
        effects.push({
          effectId: mgef.getFormID(),
          magnitude: Math.round(enchantment.getNthEffectMagnitude(i) * 100) / 100,
          area: Math.round(enchantment.getNthEffectArea(i)),
          duration: Math.round(enchantment.getNthEffectDuration(i)),
        });
      }
      if (effects.length) {
        found = { enchantment: { weapon, effects }, maxCharge: e.maxCharge || 0 };
      }
    });
  });
  return found;
};

// Thornswood #4513. Makes sure this session has the server's enchantment
// `id`, building it from `enchantment` the first time it is seen. False when
// it cannot, for the reasons ensureMadePotion gives.
export const ensureMadeEnchantment = (id: number, enchantment: MadeEnchantment): boolean => {
  const built = madeEnchantments();
  const had = built.get(id);
  if (had) {
    if (!madeEnchantmentEqual(had, enchantment)) {
      printConsole(`Made enchantment ${id.toString(16)} is already another enchantment in this session`);
      return false;
    }
    return true;
  }
  if (id < kMadeIdFirst || typeof createMadeEnchantment !== "function") {
    printConsole(`Unable to build made enchantment ${id.toString(16)}`);
    return false;
  }
  const ok = createMadeEnchantment(
    id,
    !!enchantment.weapon,
    enchantment.effects.map((e) => e.effectId),
    enchantment.effects.map((e) => e.magnitude),
    enchantment.effects.map((e) => e.area),
    enchantment.effects.map((e) => e.duration),
  );
  if (!ok) {
    printConsole(`createMadeEnchantment failed for ${id.toString(16)}`);
    return false;
  }
  built.set(id, JSON.parse(JSON.stringify(enchantment)));
  return true;
};

// Thornswood #4513: a unit enchanted with an enchantment built from the
// server's description carries that description, the way the server holds it.
const addMadeEnchantment = (e: Entry): void => {
  const enchantment = e.enchantmentId ? madeEnchantments().get(e.enchantmentId) : undefined;
  if (enchantment) {
    e.madeEnchantment = JSON.parse(JSON.stringify(enchantment));
  }
};

// Thornswood #10529: and one with a brewed poison on its blade carries what is
// in the poison.
const addMadePoison = (e: Entry): void => {
  const poison = e.poisonId ? madePotions().get(e.poisonId) : undefined;
  if (poison) {
    e.madePoison = JSON.parse(JSON.stringify(poison));
  }
};

const extractExtraData = (
  refr: ObjectReference,
  extraList: BaseExtraList | null,
  out: Entry
): void => {
  // I see that ExtraWorn is not emitted for 0xFF actors when arrows are equipped. Fixing
  const item = Game.getFormEx(out.baseId);
  if (Ammo.from(item)) {
    const actor = Actor.from(refr);
    if (actor && actor.isEquipped(item)) {
      out.worn = true;
    }
  }

  (extraList || []).forEach((extra) => {
    switch (extra.type as ExtraData["type"] | ExtraOwnership["type"]) {
      case "Health":
        out.health = healthOf({ baseId: out.baseId, count: 0, health: (extra as ExtraHealth).health });
        if (out.health === undefined) {
          delete out.health;
        }
        break;
      case "Count":
        out.count = (extra as ExtraCount).count;
        break;
      case "Enchantment":
        out.enchantmentId = (extra as ExtraEnchantment).enchantmentId;
        out.maxCharge = (extra as ExtraEnchantment).maxCharge;
        out.removeEnchantmentOnUnequip = (
          extra as ExtraEnchantment
        ).removeOnUnequip;
        break;
      case "Charge":
        out.chargePercent = (extra as ExtraCharge).charge;
        break;
      case "Poison":
        out.poisonId = (extra as ExtraPoison).poisonId;
        out.poisonCount = (extra as ExtraPoison).count;
        break;
      case "Soul":
        out.soul = (extra as ExtraSoul).soul;
        break;
      case "TextDisplayData":
        out.name = (extra as ExtraTextDisplayData).name;
        break;
      case "Worn":
        out.worn = true;
        break;
      case "WornLeft":
        out.wornLeft = true;
        break;
      case "Ownership": {
        // Thornswood #9080. What the player form or the player's faction owns
        // is this character's own, so it is no stolen mark. Arrows keep no
        // list of their own here (TESModPlatform.addItemEx), so they carry
        // none on either side.
        const ownerId = (extra as unknown as ExtraOwnership).ownerId;
        if (ownerId && ownerId !== playerBaseId && ownerId !== playerFactionId &&
            !Ammo.from(item)) {
          out.owner = ownerId;
        }
        break;
      }
    }
  });

  // Thornswood #10528. The game writes a charge on a full weapon, and on worn
  // pieces that have none to run out.
  if (out.chargePercent !== undefined) {
    const most = out.enchantmentId
      ? out.maxCharge : Weapon.from(item)?.getEnchantmentValue();
    if (!most || out.chargePercent >= most) {
      delete out.chargePercent;
    }
  }
};

// Thornswood #9080. The client is typed by the npm skyrim-platform, which
// is older than the fork's platform: it has neither the Ownership extra
// (InventoryApi.cpp) nor TESModPlatform.pushOwnerState, so both are named
// here, as clientListener.ts names the fork's other functions.
interface ExtraOwnership {
  type: "Ownership";
  ownerId: number;
}
declare module "skyrimPlatform" {
  namespace TESModPlatform {
    function pushOwnerState(ownerId: number): void;
  }
}

const playerBaseId = 0x7;
const playerFactionId = 0xdb1;

// Ordinary named rows can only match the same cropName, or a broad row whose
// missing/tempered/legacy name still needs namesEqual. Never turn that comparator
// into a new canonical equality rule. Accessors and non-primitive extras retain
// the old comparison path, including its type and exception behavior.
const indexedFields = ["health", "made", "madeEnchantment", "enchantmentId", "maxCharge",
  "removeEnchantmentOnUnequip", "chargePercent", "soul", "poisonId", "poisonCount", "worn", "wornLeft", "owner"];
const indexedPrimitiveTypes = ["undefined", "boolean", "number", "string"];
const indexedName = (entry: Entry): string | undefined => {
  const name = Object.getOwnPropertyDescriptor(entry, "name");
  if (!name || !("value" in name) || typeof name.value !== "string" || !name.value) {
    return undefined;
  }
  for (const field of indexedFields) {
    const property = Object.getOwnPropertyDescriptor(entry, field);
    if (!property) {
      if (field in entry) { return undefined; }
    } else if (!("value" in property) || (property.value !== null &&
      !indexedPrimitiveTypes.includes(typeof property.value))) {
      return undefined;
    }
  }
  if (entry.made || entry.madeEnchantment || isTempered(entry)) { return undefined; }
  return cropName(name.value);
};

const indexedBase = (entry: Entry): number | undefined => {
  const property = Object.getOwnPropertyDescriptor(entry, "baseId");
  const value = property && "value" in property ? property.value : undefined;
  return typeof value === "number" && Number.isInteger(value) && value >= 0 && value <= 0xffffffff
    ? value : undefined;
};

const entryIndex = (ignoreWorn: boolean, ignoreCharge: boolean) => {
  const entries = new Array<Entry>();
  type Row = { entry: Entry; order: number };
  type Bucket = { all: Row[]; broad: Row[]; names: Map<string, Row[]> };
  const bases = new Map<number, Bucket>();

  const find = (e: Entry): Entry | undefined => {
    const matches = (x: Entry): boolean => e.baseId === x.baseId && extrasEqual(x, e, ignoreWorn, ignoreCharge);
    const base = indexedBase(e);
    if (base === undefined) return entries.find(matches);
    const bucket = bases.get(base);
    if (!bucket) return undefined;

    // Most bases have just one stack. No name lookup can narrow it further.
    if (bucket.all.length === 1) {
      const only = bucket.all[0].entry;
      return matches(only) ? only : undefined;
    }
    const name = indexedName(e);
    if (name === undefined) return bucket.all.find((row) => matches(row.entry))?.entry;

    const named = bucket.names.get(name) || [];
    let a = 0, b = 0;
    // Merge the two disjoint candidate lists in original representative
    // order, so an earlier broad match still wins over an exact name.
    while (a < named.length || b < bucket.broad.length) {
      const row = b >= bucket.broad.length ||
        (a < named.length && named[a].order < bucket.broad[b].order)
        ? named[a++] : bucket.broad[b++];
      if (matches(row.entry)) return row.entry;
    }
    return undefined;
  };

  const append = (entry: Entry) => {
    const row = { entry, order: entries.length };
    entries.push(entry);
    const storedBase = indexedBase(entry);
    if (storedBase === undefined) return;
    let bucket = bases.get(storedBase);
    if (!bucket) {
      bucket = { all: [], broad: [], names: new Map() };
      bases.set(storedBase, bucket);
    }
    bucket.all.push(row);
    const name = indexedName(entry);
    if (name === undefined) {
      bucket.broad.push(row);
    } else {
      const named = bucket.names.get(name) || [];
      named.push(row);
      bucket.names.set(name, named);
    }
  };
  return { entries, find, append };
};

const groupEntries = (inv: Inventory, ignoreWorn: boolean, ignoreCharge: boolean) => {
  const rows = entryIndex(ignoreWorn, ignoreCharge);
  inv.entries.forEach((e) => {
    const same = rows.find(e);
    if (same) {
      same.count += e.count;
    } else {
      // Index the cloned representative: JSON can change a legacy value.
      rows.append(JSON.parse(JSON.stringify(e)));
    }
  });
  return rows;
};

const squash = (inv: Inventory, ignoreWorn = false, ignoreCharge = false): Inventory => ({
  entries: groupEntries(inv, ignoreWorn, ignoreCharge).entries.filter((x) => x.count !== 0),
});

const getExtraContainerChangesAsInventory = (
  refr: ObjectReference
): Inventory => {
  const extraContainerChanges = getExtraContainerChanges(refr.getFormID());
  const entries = new Array<Entry>();

  (extraContainerChanges || []).forEach((changesEntry) => {
    const entry: Entry = {
      baseId: changesEntry.baseId,
      count: changesEntry.countDelta,
    };

    (changesEntry.extendDataList || []).forEach((extraList) => {
      const e: Entry = {
        baseId: entry.baseId,
        count: 1,
      };
      extractExtraData(refr, extraList, e);
      entries.push(e);
      entry.count -= e.count;
    });

    if (entry.count !== 0) {
      entries.push(entry);
    }
  });

  // Thornswood #1649: a bottle built from the server's description is that
  // description, the way the server holds it.
  const built = madePotions();
  if (built.size) {
    entries.forEach((e) => {
      const made = built.get(e.baseId);
      if (made) {
        e.made = JSON.parse(JSON.stringify(made));
      }
    });
  }
  entries.forEach(addMadeEnchantment);
  entries.forEach(addMadePoison);

  let res: Inventory = { entries };
  res = squash(res);
  return res;
};

const getBaseContainerAsInventory = (refr: ObjectReference): Inventory => {
  return {
    entries: getContainer((refr.getBaseObject() as ActorBase).getFormID()),
  };
};

export const sumInventories = (lhs: Inventory, rhs: Inventory): Inventory => {
  const leftEntriesWithExtras = lhs.entries.filter((e) => hasExtras(e));
  const rightEntriesWithExtras = rhs.entries.filter((e) => hasExtras(e));
  const leftEntriesSimple = lhs.entries.filter((e) => !hasExtras(e));
  const rightEntriesSimple = rhs.entries.filter((e) => !hasExtras(e));

  leftEntriesSimple.forEach((e) => {
    const matching = rightEntriesSimple.find((x) => x.baseId === e.baseId);
    if (matching) {
      e.count += matching.count;
      matching.count = 0;
    }
  });

  return {
    entries: leftEntriesWithExtras
      .concat(rightEntriesWithExtras)
      .concat(leftEntriesSimple)
      .concat(rightEntriesSimple)
      .filter((e) => e.count !== 0),
  };
};

export const getDiff = (
  lhs: Inventory,
  rhs: Inventory,
  ignoreWorn: boolean,
  ignoreCharge = false
): Inventory => {
  // Thornswood #6721. A storage transfer compares both complete packs in
  // one update. Keep the first pack's index for the subtraction as well.
  let rows = groupEntries(JSON.parse(JSON.stringify(lhs)), ignoreWorn, ignoreCharge);
  const rhsCopy: Inventory = squash(JSON.parse(JSON.stringify(rhs)), ignoreWorn, ignoreCharge);
  // Only rebuild if grouping cancelled a row. Rows that reach zero during
  // subtraction, on the other hand, still represent later matches.
  if (rows.entries.some((e) => e.count === 0)) {
    const kept = rows.entries.filter((e) => e.count !== 0);
    rows = entryIndex(ignoreWorn, ignoreCharge);
    kept.forEach(rows.append);
  }
  rhsCopy.entries.forEach((e) => {
    const sameFromLeft = rows.find(e);
    if (sameFromLeft) {
      sameFromLeft.count -= e.count;
    } else {
      e.count *= -1;
      rows.append(e);
    }
  });

  return { entries: rows.entries.filter((x) => x.count !== 0) };
};

export const getInventory = (refr: ObjectReference, includeBoundItems = false): Inventory => {
  const inventory = squash(
    sumInventories(
      getBaseContainerAsInventory(refr),
      getExtraContainerChangesAsInventory(refr)
    )
  );
  if (!includeBoundItems && refr.getFormID() === 0x14 && inventory.entries.length > 0 &&
      typeof getActiveBoundItems === "function") {
    const bound = new Set(getActiveBoundItems(refr.getFormID()));
    inventory.entries = inventory.entries.filter((entry) => !bound.has(entry.baseId));
  }
  return inventory;
};

const basesReset = (): Set<number> => {
  if (storage["basesResetExists"] !== true) {
    storage["basesResetExists"] = true;
    storage["basesReset"] = new Set<number>();
  }
  return storage["basesReset"] as Set<number>;
};

export const acceptPreloadedInventoryBase = (refr: ObjectReference): void => {
  const base = refr.getBaseObject();
  if (base) { basesReset().add(base.getFormID()); }
};

export const resetInventoryBase = (refr: ObjectReference): boolean => {
  const base = refr.getBaseObject();
  const baseId = base ? base.getFormID() : 0;
  if (!basesReset().has(baseId)) {
    basesReset().add(baseId);
    TESModPlatform.resetContainer(base);

    refr.removeAllItems(null, false, true);
    return true;
  }
  return false;
};

/*
  THORNSWOOD PATCH (Thornswood #2146). What the game holds is taken away from
  where it lies.

  A piece was taken away by TESModPlatform.addItemEx with a negative count,
  and the native built a NEW extra list out of the entry (its health, its
  name and the rest) and handed that to RemoveItem. That list is never one
  the game holds, so which units RemoveItem took was the game's choice, not
  the diff's, and nothing checked it. A piece tempered at a bench is where
  that shows: the temper happens in the game, the server keeps the piece
  plain (recipelessCraft refuses a temper, #1384), and the game must take
  away a tempered list that also carries ExtraWorn, which the built list
  never does. When RemoveItem takes anything else, the pass adds the plain
  piece the server holds, the add announces itself ("looting boots",
  22 September), the tempered piece stays, and the difference comes back.

  So the units are picked here, out of the game's own lists as
  getExtraContainerChanges lists them, and removeInventoryItems takes those
  lists away by the game's own pointers. Units with no list of their own
  (the base container's, and those the changes count without a list) go
  last, for an entry that has no extra. Lists that are not worn go first, so
  of two equal pieces the one on the body stays.
*/
interface InventoryLists {
  lists: Entry[];
  plain: number;
  made?: Made;
}

// Thornswood #6721. Switching characters can replace a whole pack in one
// update. Keep the original order within each base for both rename passes
// and, after those and the sort, for choosing which copies to remove.
const byBase = (entries: Entry[]): Map<number, Entry[]> => {
  const groups = new Map<number, Entry[]>();
  entries.forEach(e => {
    const group = groups.get(e.baseId);
    if (group) group.push(e);
    else groups.set(e.baseId, [e]);
  });
  return groups;
};

const getInventoryLists = (refr: ObjectReference, removals: Map<number, Entry[]>): Map<number, InventoryLists> => {
  const result = new Map<number, InventoryLists>();
  removals.forEach((_, baseId) => {
    // A brewed bottle's contents belong to the form, listed or not (#1649).
    result.set(baseId, { lists: [], plain: 0, made: madePotions().get(baseId) });
  });

  // Both natives return the entire container. Read each once per batch.
  // Keep the list order the native checks again before each removal.
  (getExtraContainerChanges(refr.getFormID()) || []).forEach((changesEntry) => {
    const baseId = changesEntry.baseId;
    const group = result.get(baseId);
    if (!group) {
      return;
    }
    group.plain += changesEntry.countDelta;
    // the native's ListsOf skips an empty one, and so does this
    (changesEntry.extendDataList || []).forEach((extraList) => {
      if (!extraList) {
        return;
      }
      const e: Entry = { baseId, count: 1 };
      extractExtraData(refr, extraList, e);
      if (group.made) {
        e.made = JSON.parse(JSON.stringify(group.made));
      }
      addMadeEnchantment(e);
      addMadePoison(e);
      group.lists.push(e);
      group.plain -= e.count;
    });
  });

  getBaseContainerAsInventory(refr).entries.forEach((e) => {
    const group = result.get(e.baseId);
    if (group) {
      group.plain += e.count;
    }
  });

  return result;
};

const describeEntry = (e: Entry): string =>
  `${e.baseId.toString(16)} ${JSON.stringify(e)}`;

const takeAway = (refr: ObjectReference, entries: Entry[]): void => {
  if (!entries.length) return;
  const removals = byBase(entries);
  const snapshot = getInventoryLists(refr, removals);
  removals.forEach((pieces, baseId) => {
    const { lists, plain, made } = snapshot.get(baseId)!;
    const left = lists.map((l) => l.count);
    let plainLeft = Math.max(0, plain);
    let plainCount = 0;
    const picks = new Map<number, number>();

    const order = lists
      .map((l, i) => i)
      .sort((a, b) => Number(!!lists[a].worn || !!lists[a].wornLeft) - Number(!!lists[b].worn || !!lists[b].wornLeft));

    pieces.forEach((e) => {
      let wanted = -e.count;
      // A unit with no list has no extra but the form's own contents (#1649).
      if (madeEqual(e.made, made) && !hasExtras({ ...e, made: undefined })) {
        const n = Math.min(wanted, plainLeft);
        plainCount += n;
        plainLeft -= n;
        wanted -= n;
      }
      order.forEach((i) => {
        if (wanted === 0 || left[i] === 0 || !inventoryEntriesEqual(lists[i], e, true, true)) {
          return;
        }
        const n = Math.min(wanted, left[i]);
        picks.set(i, (picks.get(i) || 0) + n);
        left[i] -= n;
        wanted -= n;
      });
      if (wanted > 0) {
        printConsole(
          `[thornswood] inventory: the game holds ${wanted} fewer than the ` +
          `difference takes away, of ${describeEntry(e)}`
        );
      }
    });

    const indexes = Array.from(picks.keys());
    const counts = indexes.map((i) => picks.get(i) as number);
    if (indexes.length === 0 && plainCount === 0) {
      return;
    }
    printConsole(
      `removeInventoryItems(${refr.getFormID().toString(16)}, ${baseId.toString(16)}, ` +
      `${lists.length}, ${JSON.stringify(indexes.map((i, k) => [i, counts[k], lists[i]]))}, ${plainCount})`
    );
    if (!removeInventoryItems(refr.getFormID(), baseId, lists.length, indexes, counts, plainCount)) {
      printConsole(
        `[thornswood] inventory: the game refused to take away ${baseId.toString(16)} ` +
        `(paused, or its lists changed since they were read)`
      );
      return;
    }
    if (refr.getFormID() === 0x14) {
      packMoved(baseId, -counts.reduce((a, b) => a + b, plainCount));
    }
  });
};

/*
  THORNSWOOD PATCH (Thornswood #9544). What the server's pack moves in this
  person's own pack is kept count of, so it is not taken for what the game did.

  The game takes a broken lockpick away with no container to go to, and so
  does takeAway when the server's pack holds fewer: to a containerChanged
  handler the two are the same. The lockpicking game does not put the game in
  menu mode, so the server's pack is applied while it is open, and the pick
  the server took for a break was taken here again and counted as another
  break: one a second and a half, one for each pack the server sent, until
  the menu closed or the picks ran out (measured on Main, 18 December: every
  removeInventoryItems(14, a, 0, [], 1) followed by a break 17 ms later).

  So every unit the apply takes off the player is counted by base id before
  the game's event for it is delivered (the event is queued; this runs
  first), and ownRemovals takes that many off the next such events. The net
  the apply moved is kept as well, for a count of the pack taken at a
  menu's open and close (ActivationService.tellUnheardBreaks).
*/
const packTook = new Map<number, number>();
const packNet = new Map<number, number>();

const packMoved = (baseId: number, n: number): void => {
  if (!n) {
    return;
  }
  packNet.set(baseId, (packNet.get(baseId) || 0) + n);
  if (n < 0) {
    packTook.set(baseId, (packTook.get(baseId) || 0) - n);
  }
};

// Of n units of baseId that just left the player for nowhere, how many the
// server's pack took away. Each is counted once.
export const ownRemovals = (baseId: number, n: number): number => {
  const took = packTook.get(baseId) || 0;
  const mine = Math.min(took, Math.max(0, n));
  if (mine > 0) {
    packTook.set(baseId, took - mine);
  }
  return mine;
};

// What the server's pack has added to the player, less what it took, since
// this client started: two readings of it give what it moved between them.
export const packNetOnPlayer = (baseId: number): number => packNet.get(baseId) || 0;

export const applyInventory = (
  refr: ObjectReference,
  newInventory: Inventory,
  enableCrashProtection: boolean,
  ignoreWorn = false
): boolean => {
  // Inventory::Entry stores a uint32 count. Refuse the whole target before
  // changing anything; in particular, an infinite count must not enter the
  // per-piece native queue below.
  if (newInventory.entries.some((e) =>
    !e || !Number.isInteger(e.count) || e.count < 0 || e.count > 0xffffffff)) {
    printConsole("Refused inventory with an invalid item count");
    return false;
  }
  resetInventoryBase(refr);
  // Thornswood #9080: arrows carry no stolen mark in the game (see
  // extractExtraData), so the server's is left out of the comparison.
  newInventory = {
    entries: newInventory.entries.map((e) => {
      if (!e.owner || !Ammo.from(Game.getFormEx(e.baseId))) {
        return e;
      }
      const plain: Entry = { ...e };
      delete plain.owner;
      return plain;
    }),
  };
  // Thornswood #1649: every brewed bottle the server sends exists here, under
  // the server's id, before the pack is compared with it.
  newInventory.entries.forEach((e) => {
    if (e.made) {
      ensureMadePotion(e.baseId, e.made);
    }
    // Thornswood #4513: and every enchantment made on a piece, under the
    // server's id, before the piece is added with it.
    if (e.madeEnchantment && e.enchantmentId) {
      ensureMadeEnchantment(e.enchantmentId, e.madeEnchantment);
    }
    // Thornswood #10529: and the poison on a blade, whose bottle is gone.
    if (e.madePoison && e.poisonId) {
      ensureMadePotion(e.poisonId, e.madePoison);
    }
  });
  const actual = getInventory(refr);
  let diff = getDiff(newInventory, actual, ignoreWorn, true).entries;

  let res = true;

  /*
    THORNSWOOD PATCH (Thornswood #1651). A rename is applied as a rename.

    When the server renames a piece (a Thornswood piece carries its condition
    on its name, so a hit, a repair or a chest's dull clock does), the diff
    holds the piece under its old name to take away and the same piece under
    its new name to add. Taking away and adding takes a worn piece off the
    body, because the server's pack does not say what is worn (the equipment
    record does, and this applies with ignoreWorn). So each such pair is
    handed to renameInventoryItems, which renames the units where they lie.
    When no set of the game's lists holds exactly those units, the pair stays
    in the diff and is applied below as any other difference. Rename sources
    match in everything but the name (what is worn too, unless ignoreWorn).
    Whole source counts may converge on one target. Identical native name
    changes are batched so the game's complete extra lists stay in place.
  */
  const planned = new Set<Entry>();
  const plannedTargets = new Set<Entry>();
  const renames = new Map<string, {
    baseId: number; from: string; to: string; repairOnly: boolean;
    parts: { added: Entry; removed: Entry; count: number }[];
  }>();
  const removedByBase = byBase(diff.filter(x => x.count < 0));
  const candidatesFor = (added: Entry): Entry[] => (removedByBase.get(added.baseId) || []).filter((x) =>
      !planned.has(x) && !namesEqual(x, added) &&
      inventoryEntriesEqualExceptName(x, added, ignoreWorn, true));
  const plan = (added: Entry, sources: Entry[], repair = false): void => {
    // A repair can squash several old conditions into one target count.
    // Plan only whole source differences whose total exactly matches it.
    if (!sources.length || sources.reduce((sum, x) => sum - x.count, 0) !== added.count) {
      return;
    }
    const f = Game.getFormEx(added.baseId);
    if (!f) {
      return;
    }
    // The old name as the game spells it. When the server still holds some
    // of the piece, getDiff hands back the server's spelling ("loxsword" for
    // the game's "loxsword (Legendary)", none for the game's "Iron Sword"),
    // and the game renames by its own.
    const to = added.name ? cropName(added.name) : f.getName();
    sources.forEach((removed) => {
      const held = actual.entries.find((x) => inventoryEntriesEqual(x, removed, true, true));
      const from = (held || removed).name || "";
      const key = JSON.stringify([added.baseId, from, to]);
      let batch = renames.get(key);
      if (!batch) {
        batch = { baseId: added.baseId, from, to, repairOnly: repair, parts: [] };
        renames.set(key, batch);
      }
      batch.repairOnly = batch.repairOnly && repair;
      batch.parts.push({ added, removed, count: -removed.count });
      planned.add(removed);
    });
    plannedTargets.add(added);
  };
  // Reserve each condition-to-bare-name group before a generic rename can
  // consume one of its equal-count sources under another custom name.
  diff.filter((x) => x.count > 0).forEach((added) => {
    const sources = candidatesFor(added).filter((removed) => {
      const stripped = removed.name?.replace(isTempered(removed)
        ? / \(\d+%\)(?= \([^()]+\)$|$)/ : / \(\d+%\)$/, "");
      return stripped !== removed.name && namesEqual({ ...removed, name: stripped }, added);
    });
    plan(added, sources, true);
  });
  diff.filter((x) => x.count > 0 && !plannedTargets.has(x)).forEach((added) => {
    const candidates = candidatesFor(added);
    const exact = candidates.find((x) => x.count === -added.count);
    plan(added, exact ? [exact] : candidates);
  });
  let renamed = false;
  for (const batch of Array.from(renames.values())) {
    const count = batch.parts.reduce((sum, part) => sum + part.count, 0);
    if (!renameInventoryItems(refr.getFormID(), batch.baseId, batch.from, batch.to, count)) {
      const sourceCount = actual.entries.filter((x) =>
        x.baseId === batch.baseId && (x.name || "") === batch.from)
        .reduce((sum, x) => sum + x.count, 0);
      if (batch.repairOnly && sourceCount === count) {
        // A complete condition repair must not rebuild worn gear after a
        // transient refusal. Its next diff is read after the native queue.
        printConsole("Equipment repair is waiting for an in-place name update");
        return false;
      }
      continue;
    }
    batch.parts.forEach(({added, removed, count}) => {
      added.count -= count;
      removed.count += count;
    });
    renamed = true;
    if (enableCrashProtection) { break; }
  }
  if (renamed) {
    diff = diff.filter((e) => e.count !== 0);
    if (enableCrashProtection) {
      return diff.length === 0;
    }
  }

  diff.sort((a, b) => (a.count < b.count ? -1 : 1));
  if (enableCrashProtection && diff.length > 1) {
    res = false;
    diff = diff.slice(0, 1);
  }

  takeAway(refr, diff.filter((e) => e.count < 0));

  diff.filter((e) => e.count > 0).forEach((e) => {
    let absCount = Math.abs(e.count);

    let queueNiNodeUpdateNeeded = false;

    const worn = !!e.worn;
    const wornLeft = !!e.wornLeft;

    let oneStepCount = e.count / absCount;

    const f = Game.getFormEx(e.baseId);
    if (!f) {
      return printConsole(`Bad form ID ${e.baseId.toString(16)}`);
    }
    const type = f.getType();
    // For misc items, potions and ingredients we don't want to split them into multiple items
    // This was made to fix a performance issue with users having 10000+ of misc items (i.e. gold)
    if (
      type === FormType.Misc ||
      type === FormType.Potion ||
      type === FormType.Ingredient
    ) {
      absCount = 1;
      oneStepCount = e.count;
    } else {
      if (e.count > 1 && Ammo.from(Game.getFormEx(e.baseId))) {
        absCount = 1;
        oneStepCount = e.count;
        if (e.count > 60000) {
          // Why would actor have 60k arrows?
          e.count = 1;
        }
      }
    }

    /*
      THORNSWOOD PATCH (Thornswood #7175). The same item stacks in one row.

      addItemEx made an extra list for every add that names the item, and
      an item the server sends with no name of its own was given the form's
      name, so every add of it came with a list of its own. The game shows
      each such list as a row, so Firewood added five at one time and three
      at another stood in the pack as "Firewood (5)" and "Firewood (3)". An
      item that is never worn and never carries a condition on its name is
      now added with no name when the server gives it none: with nothing
      else on it, addItemEx makes no list, the units join the ones already
      there, and takeAway takes such units as plain ones (#2146).
    */
    const plainName = !e.name && !worn && !wornLeft && !e.owner && (
      type === FormType.Misc ||
      type === FormType.Potion ||
      type === FormType.Ingredient ||
      type === FormType.Book ||
      type === FormType.SoulGem ||
      type === FormType.Key
    );

    for (let i = 0; i < absCount; ++i) {
      if (worn || wornLeft) {
        TESModPlatform.pushWornState(!!worn, !!wornLeft);
        queueNiNodeUpdateNeeded = true;
      }
      // Thornswood #9080: the stolen mark, for this add only.
      if (e.owner) {
        TESModPlatform.pushOwnerState(e.owner | 0);
      }

      let addItemExArgs: [
        ObjectReference,
        Form,
        number,
        number,
        Enchantment | null,
        number,
        boolean,
        number,
        string,
        number,
        Potion | null,
        number,
      ];

      addItemExArgs = [
        refr,
        f,
        oneStepCount,
        e.health ? e.health : 1,
        e.enchantmentId
          ? Enchantment.from(Game.getFormEx(e.enchantmentId))
          : null,
        e.maxCharge ? e.maxCharge : 0,
        !!e.removeEnchantmentOnUnequip,
        e.chargePercent ?? -1,
        e.name ? cropName(e.name) : plainName ? "" : f.getName(),
        e.soul ? e.soul : 0,
        e.poisonId ? Potion.from(Game.getFormEx(e.poisonId)) : null,
        e.poisonCount ? e.poisonCount : 0
      ];

      const argsToPrint = addItemExArgs.map((arg) => {
        if (arg instanceof ObjectReference) {
          return `ObjectReference(${arg.getFormID().toString(16)})`;
        } else if (arg instanceof Form) {
          return `Form(${arg.getFormID().toString(16)})`;
        } else {
          return JSON.stringify(arg);
        }
      });

      printConsole(
        `TESModPlatform.addItemEx(${argsToPrint.join(", ")})` +
        (e.owner ? ` owner ${e.owner.toString(16)}` : "")
      );

      TESModPlatform.addItemEx(...addItemExArgs);
    }
    if (refr.getFormID() === 0x14) {
      packMoved(e.baseId, e.count);
    }

    if (queueNiNodeUpdateNeeded) {
      const ac = Actor.from(refr);
      if (ac) {
        ac.queueNiNodeUpdate();
      }
    }
  });

  return res;
};
