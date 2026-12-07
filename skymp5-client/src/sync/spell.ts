import { Actor, ActorBase, Game, Spell, printConsole } from 'skyrimPlatform';

// THORNSWOOD (#8180). The spells the server owns on this character, cleared
// at every spawn so the server's list is put back on a clean slate. Not every
// spell on the actor: the game and the mods put abilities and powers of their
// own on the player when a game loads (Emote Menu, Cathedral Weathers'
// trigger spell, a worn armour set's bonus), which the server never sent and
// has no say over, and a 28 Nov Main session's spawn took nine of them off.
// What the server owns:
//   - every spell it sent this game, in a spawn's list or by Actor.AddSpell
//     (noteServerSpells), so a character switch takes the last character's
//     spells, blessings included, off before the next one's go on;
//   - every spell cast from the hands that is not an ability, because those
//     are what a tome or a mod's spell menu teaches, and only the server's
//     list may say a person knows one (college.ts, "a menu");
//   - the Player record's spells but its abilities (#1688): Flames and
//     Healing, if a load order gives the record them.
// Everything else stays: abilities, powers, lesser powers, diseases.
export const removeAllSpells = (actor: Actor) => {
  let spellToRemove = new Array<Spell>();

  for (let i = 0; i < actor.getSpellCount(); i++) {
    const spell = actor.getNthSpell(i);

    if (spell && isServerOwnedSpell(spell)) {
      spellToRemove.push(spell);
    }
  }

  // THORNSWOOD (#1688). The spells on the actor's base record as well. The
  // local player is the Player record (0x7), every person on the server is
  // created on it, and its spell list is what a new game starts with: Flames
  // and Healing. getNthSpell above only walks the spells added to the actor,
  // so those two stayed in the magic menu, castable, whatever the server's
  // list said. The server no longer counts them as held (MpActor
  // IsSpellLearnedFromBase), so the list the server sends is the whole of
  // what a person casts. The record's abilities stay (PCHealRateCombat),
  // as the server keeps them: see isPlayerRecordAbility.
  for (let spell of playerRecordSpellsToDrop(actor)) {
    if (spellToRemove.some((s) => s.getFormID() === spell.getFormID())) {
      continue;
    }
    spellToRemove.push(spell);
  }

  for (let spell of spellToRemove) {
    const removeResult = actor.removeSpell(spell);
    printConsole(
      `removeResult: ${removeResult}, spellIdToRemove: ${spell
        .getFormID()
        .toString(16)}, spellName: ${spell.getName()}`,
    );
  }
};

// Every spell id the server has sent this client since the scripts loaded.
const serverSentSpells = new Set<number>();

// THORNSWOOD (#8180). Called with a spawn's list (learnSpells) and with each
// Actor.AddSpell the server sends the player (spSnippetService.ts).
export const noteServerSpells = (spellIds: Array<number>) => {
  for (const id of spellIds) {
    serverSentSpells.add(id);
  }
};

// Skyrim.esm's equip slots a spell is cast from: RightHand, LeftHand,
// EitherHand, BothHands. A power or a lesser power is cast with the voice
// (VoiceEquip 0x25bee).
const kHandSlots = [0x13f42, 0x13f43, 0x13f44, 0x13f45];

// A spell the player casts from a hand. Abilities often carry EitherHand in
// their record too, so a spell all of whose effects are constant effects is
// not one (isPlayerRecordAbility).
export const isHandCastSpell = (spell: Spell): boolean => {
  const slot = spell.getEquipType();
  if (!slot || kHandSlots.indexOf(slot.getFormID()) === -1) {
    return false;
  }
  return !isPlayerRecordAbility(spell);
};

export const isServerOwnedSpell = (spell: Spell): boolean =>
  serverSentSpells.has(spell.getFormID()) || isHandCastSpell(spell);

const kPlayerRecordId = 0x7;
const kConstantEffect = 0;

// An ability is a constant effect spell, and the Skyrim Platform has no call
// for a spell's SPIT type, so a spell all of whose effects are constant
// effects is taken for one. Flames and Healing are concentration spells.
export const isPlayerRecordAbility = (spell: Spell): boolean => {
  const n = spell.getNumEffects();
  if (n <= 0) {
    return false;
  }
  for (let i = 0; i < n; i++) {
    const effect = spell.getNthEffectMagicEffect(i);
    if (!effect || effect.getCastingType() !== kConstantEffect) {
      return false;
    }
  }
  return true;
};

// The spells on the Player record a person does not hold: every one of its
// spell list but its abilities. Nothing for any other actor.
export const playerRecordSpellsToDrop = (actor: Actor): Array<Spell> => {
  const base = ActorBase.from(actor.getBaseObject());
  if (!base || base.getFormID() !== kPlayerRecordId) {
    return [];
  }
  const res = new Array<Spell>();
  const count = base.getSpellCount();
  for (let i = 0; i < count; i++) {
    const spell = base.getNthSpell(i);
    if (spell && !isPlayerRecordAbility(spell)) {
      res.push(spell);
    }
  }
  return res;
};

export const learnSpells = (actor: Actor, spellsIds: Array<number>) => {
  noteServerSpells(spellsIds);
  for (let spellId of spellsIds) {
    const spell = Spell.from(Game.getFormEx(spellId));

    if (spell) {
      const addResult = actor.addSpell(spell, false);
      printConsole(
        `addResult: ${addResult}, spellIdToLearn: ${spell
          .getFormID()
          .toString(16)}, spellName: ${spell.getName()}`,
      );
    }
  }
};
