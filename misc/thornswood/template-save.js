'use strict';
// misc/thornswood/template-save.js
//
// Reads skyrim-platform's template save (skyrim_platform/assets/template.ess),
// the save LoadGame.cpp builds every starting save from, and finds the change
// forms in it that carry a door's or a container's lock (Thornswood #7510).
//
// WHY. The template came from upstream, and it is a save of somebody's game.
// 64 of its REFR change forms carry CHANGE_OBJECT_EXTRA_LOCK (0x1000): the
// lock those references had when it was saved. Skyrim takes a saved lock over
// the plugins, so every client loaded 63 town doors locked (Whiterun Stables,
// Arnleif and Sons, Radiant Raiment and 60 more) though Thornswood-Last.esp
// takes the lock off every one of them. A starting save says where the
// character stands; it keeps no lock of anybody's world.
//
//   node misc/thornswood/template-save.js            lists them and what the player holds, exits 1 if any
//   node misc/thornswood/template-save.js --write    writes the template without them, the player bare
//
// --write drops each such change form whole and puts the body back zlib
// compressed (the reader in savefile/src/SFReader.cpp takes zlib, and
// LoadGame::Run writes zlib anyway). Nothing else in the save changes.
// skymp5-client/test-template-save-locks.js holds the template to none.
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const TEMPLATE = path.join(__dirname, '..', '..', 'skyrim-platform', 'src', 'platform_se',
  'skyrim_platform', 'assets', 'template.ess');

// UESP, Skyrim save file format, change flags of a REFR change form.
const CHANGE_OBJECT_EXTRA_LOCK = 0x00001000;
const TYPE_REFR = 0;

const COMPRESSION_NONE = 0, COMPRESSION_ZLIB = 1, COMPRESSION_LZ4 = 2;

// An LZ4 block (no frame): the token's high nibble is the literal length and
// its low nibble the match length less 4, 15 meaning more bytes follow; then
// the literals, a 2-byte offset back into the output, and the match.
function lz4Block(src, size) {
  const out = Buffer.alloc(size);
  let s = 0, d = 0;
  while (s < src.length) {
    const token = src[s++];
    let lit = token >> 4;
    if (lit === 15) { let b; do { b = src[s++]; lit += b; } while (b === 255); }
    if (s + lit > src.length || d + lit > size) throw new Error('LZ4 literals run past the block');
    src.copy(out, d, s, s + lit); s += lit; d += lit;
    if (s >= src.length) break;
    const off = src[s] | (src[s + 1] << 8); s += 2;
    if (off === 0 || off > d) throw new Error('LZ4 offset points before the output');
    let len = token & 15;
    if (len === 15) { let b; do { b = src[s++]; len += b; } while (b === 255); }
    len += 4;
    if (d + len > size) throw new Error('LZ4 match runs past the stated length');
    for (let i = 0; i < len; i++, d++) out[d] = out[d - off];
  }
  if (d !== size) throw new Error('LZ4 block does not decode to its stated length');
  return out;
}

// The save as SFReader sees it: everything up to the end of the screenshot,
// then the body in place of the two lengths and the compressed bytes, so the
// file location table's offsets index it.
function read(buf) {
  let p = 0;
  const u8 = () => buf[p++];
  const u16 = () => { const v = buf.readUInt16LE(p); p += 2; return v; };
  const u32 = () => { const v = buf.readUInt32LE(p); p += 4; return v; };
  const wstr = () => { const n = u16(); const s = buf.toString('latin1', p, p + n); p += n; return s; };
  if (buf.toString('latin1', 0, 13) !== 'TESV_SAVEGAME') throw new Error('not a Skyrim save');
  p = 13;
  const headerSize = u32();
  const headerStart = p;
  const version = u32();
  u32(); wstr(); u32(); wstr(); wstr(); wstr(); u16(); p += 4; p += 4; p += 8;
  const shotW = u32(), shotH = u32();
  const compressionAt = p;
  const compression = version >= 12 ? u16() : COMPRESSION_NONE;
  if (p - headerStart !== headerSize) throw new Error('save header size does not match the header');
  p += shotW * shotH * (version >= 12 ? 4 : 3);
  const shotEnd = p;
  let body;
  if (compression === COMPRESSION_NONE) {
    body = buf.subarray(shotEnd);
  } else {
    const ulen = buf.readUInt32LE(p), clen = buf.readUInt32LE(p + 4);
    const packed = buf.subarray(p + 8, p + 8 + clen);
    body = compression === COMPRESSION_ZLIB ? zlib.inflateSync(packed) : lz4Block(packed, ulen);
    if (body.length !== ulen) throw new Error('save body is not its stated length');
  }
  const flat = Buffer.concat([buf.subarray(0, shotEnd), body]);
  // Read on in the flattened save.
  buf = flat; p = shotEnd;
  const formVersion = u8();
  const pluginInfoSize = u32();
  const pluginsAt = p;
  const plugins = [];
  for (let n = u8(), i = 0; i < n; i++) plugins.push(wstr());
  if (formVersion >= 78) { for (let n = u16(), i = 0; i < n; i++) wstr(); }
  if (p - pluginsAt !== pluginInfoSize) throw new Error('plugin info size does not match its lists');
  const tableAt = p;
  const table = [];
  for (let i = 0; i < 10; i++) table.push(u32());
  const [formIdArrayAt, , g1At, , changeFormsAt, , , , , changeFormCount] = table;
  if (g1At !== tableAt + 4 * 25) throw new Error('the file location table does not index this body');
  const formIds = [];
  for (let n = flat.readUInt32LE(formIdArrayAt), i = 0; i < n; i++) formIds.push(flat.readUInt32LE(formIdArrayAt + 4 + 4 * i));
  const forms = [];
  p = changeFormsAt;
  for (let i = 0; i < changeFormCount; i++) {
    const at = p;
    const ref = (flat[p] << 16) | (flat[p + 1] << 8) | flat[p + 2]; p += 3;
    const flags = u32(); const type = u8(); u8();
    const width = type >> 6;
    const l1 = width === 0 ? u8() : width === 1 ? u16() : u32();
    const l2 = width === 0 ? u8() : width === 1 ? u16() : u32();
    const dataAt = p;
    p += l1;
    const kind = ref >>> 22, index = ref & 0x3fffff;
    const formId = kind === 0 ? (index > 0 && index <= formIds.length ? formIds[index - 1] : null)
      : kind === 1 ? index : kind === 2 ? (0xff000000 | index) >>> 0 : null;
    forms.push({ at, end: p, dataAt, l1, l2, width, flags, type: type & 0x3f, formId });
  }
  if (p !== table[5]) throw new Error('the change forms do not end where global data table 3 starts');
  return { flat, shotEnd, compressionAt, tableAt, forms, plugins, formIds };
}

function locks(save) {
  return save.forms.filter((f) => f.type === TYPE_REFR && (f.flags & CHANGE_OBJECT_EXTRA_LOCK));
}

function name(save, f) {
  if (f.formId === null) return 'an unresolved reference';
  const top = f.formId >>> 24;
  return (f.formId & 0xffffff).toString(16) + ':' + (save.plugins[top] || ('plugin ' + top));
}

// The save without the given change forms, its body zlib compressed.
function without(save, drop) {
  return rewrite(save, drop, new Map());
}

// The save with the given change forms dropped and others given new bytes
// (a Map of form to the whole change form, header included), its body zlib
// compressed.
function rewrite(save, drop, replace, questData) {
  const flat = save.flat;
  const gone = new Set(drop);
  const parts = [];
  let cut = 0;
  const formsAt = flat.readUInt32LE(save.tableAt + 16);
  parts.push(flat.subarray(save.shotEnd, questData ? questData.at : formsAt));
  if (questData) {
    parts.push(questData.bytes, flat.subarray(questData.end, formsAt));
  }
  for (const f of save.forms) {
    if (gone.has(f)) { cut += f.end - f.at; continue; }
    if (replace.has(f)) {
      const bytes = replace.get(f);
      cut += (f.end - f.at) - bytes.length;
      parts.push(bytes);
      continue;
    }
    parts.push(flat.subarray(f.at, f.end));
  }
  const lastForm = save.forms.length ? save.forms[save.forms.length - 1].end : formsAt;
  parts.push(flat.subarray(lastForm));
  const body = Buffer.concat(parts);
  // Offsets are of the flattened save; the table sits inside the body.
  const t = save.tableAt - save.shotEnd;
  const fix = (i, d) => body.writeUInt32LE(body.readUInt32LE(t + 4 * i) - d, t + 4 * i);
  const g3 = body.readUInt32LE(t + 20);
  const questCut = questData ? questData.end - questData.at - questData.bytes.length : 0;
  fix(0, cut + questCut); // form id array
  fix(1, cut + questCut); // unknown table 3
  fix(4, questCut); // change forms
  fix(5, cut + questCut); // global data table 3
  if (g3 < formsAt) throw new Error('global data table 3 comes before the change forms');
  body.writeUInt32LE(body.readUInt32LE(t + 36) - gone.size, t + 36); // change form count
  const head = Buffer.from(flat.subarray(0, save.shotEnd));
  head.writeUInt16LE(COMPRESSION_ZLIB, save.compressionAt);
  const packed = zlib.deflateSync(body);
  const lens = Buffer.alloc(8);
  lens.writeUInt32LE(body.length, 0);
  lens.writeUInt32LE(packed.length, 4);
  return Buffer.concat([head, lens, packed]);
}

// THE PLAYER'S PACK AND HANDS (Thornswood #7466, #6488, #6592, and #2039,
// #3101 before them).
//
// The template was made by a coc from the main menu (the 5 Oct note in the
// fork's history), and that game hands the character the Player record's
// starting gear: the iron armour outfit and an Iron War Axe, all of it worn.
// So the player's change form here (ACHR 0x14) carried six pack entries, the
// axe among them with the worn flag, and its two saved behaviour graphs say
// iRightHandType 3, a war axe in the right hand. Every starting save is built
// from it, so every character loads holding that axe:
//   - a menu-picked character keeps the template's pack until the client's
//     first pass, which empties the Player record's own container
//     (TESModPlatform.resetContainer) and then calls removeAllItems. The axe
//     came from that container, so its count is then 0 and removeAllItems
//     passes it by, but its worn entry is still there and the hand still
//     holds it: equipped, in no pack, weighing nothing, drawn and swung with
//     no model (the front's line on 8 Oct: right object 13790 (Iron War Axe),
//     right weapon none, iRightHandType 3).
//   - a new character's pack is written over (InitialInventory::Replace), so
//     the axe goes, but the graph is not touched, so readying the fists with
//     nothing in either hand still plays the war axe's draw and swing until
//     something is equipped in that hand.
// A starting save says where the character stands. It carries nothing in the
// pack and nothing in the hands; the server sends what the character has.
//
// THE THIRD COPY, AND WHY THE TEMPLATE WAS MADE AGAIN. Further on in the
// player's form, past the two graphs and the actor values, the actor's own
// record named the axe twice with the RightHand equip slot (0x13F42) between:
// 01 00 00 00 41 37 90 41 3f 42 00 00 00 41 37 90 00 00 00 00. Nothing written
// says how that part of an ACHR form is laid out (UESP leaves it unparsed), so
// it was not edited by guess. On 6 Dec 2026 the template was made again
// instead, by the game, on One: plain SkyrimSE 1.6.1170 from a folder holding
// only the five masters and _ResourcePack, coc qasmoke from the main menu,
// player.unequipall, player.additem f 1, save. That save names no hand slot
// and no axe anywhere in the player's form; --write then emptied its pack and
// dropped its saved locks. handProblems names any equip slot the player's form
// points at, so a held item there cannot come back unseen.
const PLAYER_REF = 0x14;
const TYPE_ACHR = 1;
const RIGHT_HAND_TYPE = 'iRightHandType';
// Skyrim.esm's equip slots, as the save writes a RefID to them (type 1, a
// form of the first master: 0x40 in the top bits): RightHand, LeftHand,
// EitherHand, BothHands.
const HAND_SLOTS = [0x13f42, 0x13f43, 0x13f44, 0x13f45];
const GRAPH_INT = 1;

function playerForm(save) {
  return save.forms.find((f) => f.type === TYPE_ACHR && f.formId === PLAYER_REF) || null;
}

function formData(save, f) {
  const raw = save.flat.subarray(f.dataAt, f.dataAt + f.l1);
  return f.l2 > 0 ? zlib.inflateSync(raw) : Buffer.from(raw);
}

// The pack of the player's change form, read the way InitialInventory.h reads
// it: 27 bytes of place and angle and two actor integers, the extra list, then
// the inventory, each entry a RefID, a count delta and its extra lists.
function pack(save, data) {
  let p = 0;
  const byte = () => { if (p >= data.length) throw new Error('the player form ends inside its pack'); return data[p++]; };
  const count = () => {
    const first = byte(); const kind = first & 3;
    if (kind === 3) throw new Error('a count of size type 3 in the player form');
    let v = first;
    for (let i = 1; i <= kind; i++) v |= byte() << (8 * i);
    return v >>> 2;
  };
  const refId = () => {
    const r = (byte() << 16) | (byte() << 8) | byte();
    const kind = r >>> 22, index = r & 0x3fffff;
    return kind === 0 ? (index > 0 && index <= save.formIds.length ? save.formIds[index - 1] : null)
      : kind === 1 ? index : kind === 2 ? (0xff000000 | index) >>> 0 : null;
  };
  const extra = (into, depth) => {
    if (depth > 16) throw new Error('extra lists nested too deep in the player form');
    const type = byte();
    if (type === 4 || type === 8 || type === 12) {
      for (let i = 0; i < type / 4; i++) extra(into, depth + 1);
    } else if (type === 22) { into.worn = true;
    } else if (type === 23) { into.wornLeft = true;
    } else if (type === 0) {
    } else if (type === 142 || type === 112) { p += 3;
    } else if (type === 136) { const n = count(); p += n * 7; // quest alias RefID and index
    } else { throw new Error('an extra of type ' + type + ' in the player form'); }
  };
  const extras = (into) => { for (let n = count(), i = 0; i < n; i++) extra(into, 0); };
  p = 27 + 8;
  extras({});
  const begin = p;
  const entries = [];
  for (let n = count(), i = 0; i < n; i++) {
    const e = { baseId: refId(), delta: data.readInt32LE(p), worn: false, wornLeft: false };
    p += 4;
    extras(e);
    entries.push(e);
  }
  return { begin, end: p, entries };
}

// Every saved iRightHandType of the player's behaviour graphs: where its int
// sits and what it says.
function rightHandTypes(data) {
  const name = Buffer.from(RIGHT_HAND_TYPE, 'latin1');
  const found = [];
  for (let at = data.indexOf(name); at >= 0; at = data.indexOf(name, at + 1)) {
    if (at < 2 || data.readUInt16LE(at - 2) !== name.length) continue;
    const typeAt = at + name.length;
    if (data[typeAt] !== GRAPH_INT) throw new Error('iRightHandType is not saved as an int');
    found.push({ valueAt: typeAt + 1, value: data.readInt32LE(typeAt + 1) });
  }
  return found;
}

// What the player of a save holds: its pack's entries and its hand types.
function hands(save) {
  const f = playerForm(save);
  if (!f) throw new Error('the save has no change form for the player');
  const data = formData(save, f);
  return { form: f, data, pack: pack(save, data), rightHandTypes: rightHandTypes(data) };
}

// The player's change form with nothing in the pack and nothing in the right
// hand, stored the way it was (plain or zlib) and its lengths in the same width.
function bareHands(save) {
  const h = hands(save);
  const data = Buffer.concat([h.data.subarray(0, h.pack.begin), Buffer.from([0]), h.data.subarray(h.pack.end)]);
  for (const t of rightHandTypes(data)) data.writeInt32LE(0, t.valueAt);
  const f = h.form;
  const stored = f.l2 > 0 ? zlib.deflateSync(data) : data;
  const head = Buffer.from(save.flat.subarray(f.at, f.dataAt));
  const lens = 9;
  const max = f.width === 0 ? 0xff : f.width === 1 ? 0xffff : 0xffffffff;
  if (stored.length > max || data.length > max) throw new Error('the player form no longer fits its length width');
  const write = (v, at) => (f.width === 0 ? head.writeUInt8(v, at) : f.width === 1 ? head.writeUInt16LE(v, at) : head.writeUInt32LE(v, at));
  const w = f.width === 0 ? 1 : f.width === 1 ? 2 : 4;
  write(stored.length, lens);
  write(f.l2 > 0 ? data.length : 0, lens + w);
  return { form: f, bytes: Buffer.concat([head, stored]) };
}

// What is wrong with the player's pack and hands, in words; empty when nothing is.
function handProblems(save) {
  const h = hands(save);
  const out = [];
  for (const e of h.pack.entries) {
    const id = e.baseId === null ? 'an unresolved form' : e.baseId.toString(16);
    out.push('the pack holds ' + id + ' (count delta ' + e.delta + (e.worn ? ', worn' : '') + (e.wornLeft ? ', worn left' : '') + ')');
  }
  for (const t of h.rightHandTypes) if (t.value !== 0) out.push('a behaviour graph says iRightHandType ' + t.value);
  for (const slot of HAND_SLOTS) {
    const ref = Buffer.from([0x40 | (slot >> 16), (slot >> 8) & 0xff, slot & 0xff]);
    const at = h.data.indexOf(ref);
    if (at >= 0) out.push('the actor record names the hand slot ' + slot.toString(16) + ' at byte ' + at);
  }
  return out;
}

// THE RECORDS THORNSWOOD'S PLUGINS CHANGE (Thornswood #7515, #8365).
//
// The template is a new game of the base game, made with the five masters
// alone (6 Dec 2026, above), and that game saved the state of thousands of
// the masters' records: actors its AI moved, leveled actors it drew, packs it
// filled, flags its start-up scripts set, quests it started, cells it saw.
// Skyrim applies each such change form over the plugins, so for the parts it
// names the base game's state wins over Thornswood-Last.esp and
// Thornswood-Content.esp. Measured on 7 Dec 2026 against the content build of
// recipe 78aec2f2:
//   - 1118 REFR and ACHR change forms carried state over a reference the
//     plugins change. 14 carried the form flags of an actor
//     Thornswood-Last.esp turns off (initially disabled), so the save turned it
//     back on and every client drew it until the client's world cleaner took
//     it away (the flash Build-LastPlugin.py was written to end); the others a
//     position, a cell, a drawn leveled actor, a pack, an encounter zone or a
//     package for an actor it turns off, and three where physics left a
//     reference it turns off (#7515).
//   - 379 of the 431 quest change forms were quests Thornswood-Last.esp stops
//     (Start Game Enabled cleared, a condition that is never true put first),
//     saved running and Start Game Enabled (quest flags 0x0011): the gate
//     guard's stop talk DialogueWhiterunGuardGateStop, DialogueGeneric,
//     DialogueCrimeGuards and 376 more ran in every game (#8365).
//   - all 110 cell change forms (CHANGE_CELL_FLAGS) were cells the plugins
//     override (#8365).
//
// misc/thornswood/plugin-records.js keeps the list of those records
// (thornswood-plugin-records.txt.gz), and Thornswood's checks hold the pinned
// template to each content build the same way (#8366). A change form of a
// record in it goes whole, and the record loads as the plugins leave it,
// except the player's own forms (0x14 and 0x7) and forms with only
// promotion or game-only extras. Promotion can include an initial position.
// See movedDoors for doors repositioned by the collection's other plugins.
const CHANGE_REFR_PROMOTED = 0x02000000;
const CHANGE_REFR_EXTRA_GAME_ONLY = 0x80000000;
const SAYS_NOTHING_A_PLUGIN_SAYS = (CHANGE_REFR_PROMOTED | CHANGE_REFR_EXTRA_GAME_ONLY) >>> 0;
const PLAYER_BASE = 0x7;

function refKey(save, f) {
  if (f.formId === null) return null;
  const top = f.formId >>> 24;
  if (top >= save.plugins.length) return null;
  return (f.formId & 0xffffff).toString(16) + ':' + save.plugins[top].toLowerCase();
}

// WindhelmSSE and CWE move the docks gate into its frame (#9523). Neither
// is in the list of Thornswood's own plugin records. The starting save's
// promoted REFR (0x82000000) carries the original world and transform even
// without CHANGE_REFR_MOVE. Loading it leaves a gap beside the closed gate.
// Leave the whole door to the winning plugin, whatever that position is.
function movedDoors(save) {
  return save.forms.filter((f) => f.type === TYPE_REFR && refKey(save, f) === 'a17d3:skyrim.esm');
}

// THE ACTORS PLACED IN THE WORLD (Thornswood #8366). A list of what the
// plugins change is only true of the content build it was read from. Between
// the build of 13 Dec 2026 and the one of 23 Dec the plugins took on 136 more
// of the masters' placed actors, and the template still held a place, a drawn
// leveled actor or a pack for each, which win over the plugins: the third
// time in three weeks, each one a new list, a new template, a new engine and
// a new pin after people already had the content. Nothing in a starting save
// needs any of it. The server says which actors there are, where they stand
// and what they hold, and the plugins say the rest. So every masters' placed
// actor's form that says something a plugin says goes, on the list or not,
// and no content build can meet one again. The four actors the saved game
// made itself (0xff ids) are no plugin's, and stay.
function placedActors(save) {
  return save.forms.filter((f) => f.type === TYPE_ACHR && f.formId !== PLAYER_REF && refKey(save, f) !== null &&
    ((f.flags & ~SAYS_NOTHING_A_PLUGIN_SAYS) >>> 0) !== 0);
}

// The change forms whose saved state the game would apply over a record in
// records (a Set of "hex:plugin", plugin in lower case).
function overrides(save, records) {
  return save.forms.filter((f) => {
    if (f.formId === PLAYER_REF || f.formId === PLAYER_BASE) return false;
    if ((f.type === TYPE_REFR || f.type === TYPE_ACHR) && ((f.flags & ~SAYS_NOTHING_A_PLUGIN_SAYS) >>> 0) === 0) return false;
    return records.has(refKey(save, f));
  });
}

// In the starting save's Quest Static Data, stopped quests must not carry
// saved running references. Loading that state can invoke their shutdown
// stages, which include the Bards College's vanilla skill rewards (#8773).
function stoppedQuestData(save, stopped) {
  const { flat, tableAt } = save;
  const tableEnd = flat.readUInt32LE(tableAt + 16);
  let at = flat.readUInt32LE(tableAt + 12);
  while (at + 8 <= tableEnd) {
    const end = at + 8 + flat.readUInt32LE(at + 4);
    if (end > tableEnd) throw new Error('invalid global data block in table 2');
    if (flat.readUInt32LE(at) !== 107) { at = end; continue; }
    const payload = flat.subarray(at + 8, end);
    // The starting template has no quest-run items in the first two
    // lists. Refuse a different layout instead of guessing at its offsets.
    if (payload.readUInt32LE(0) || payload.readUInt32LE(4)) {
      throw new Error('unexpected quest-run items in the starting template');
    }
    let pos = 8;
    const result = [payload.subarray(0, pos)];
    let removed = 0;
    let retained = 0;
    for (let i = 2; i <= 4; i++) {
      const count = payload.readUInt32LE(pos);
      pos += 4;
      if (count > Math.floor((payload.length - pos) / 3)) {
        throw new Error('quest reference list extends beyond its block');
      }
      const refs = [];
      for (let j = 0; j < count; j++, pos += 3) {
        const ref = payload.readUIntBE(pos, 3);
        const index = ref & 0x3fffff;
        const kind = ref >>> 22;
        let formId = null;
        if (kind === 0) formId = save.formIds[index - 1] ?? null;
        else if (kind === 1) formId = index;
        if (stopped.has(refKey(save, { formId }))) removed++;
        else refs.push(payload.subarray(pos, pos + 3));
      }
      const size = Buffer.alloc(4);
      size.writeUInt32LE(refs.length);
      retained += refs.length;
      result.push(size, ...refs);
    }
    result.push(payload.subarray(pos));
    const body = Buffer.concat(result);
    const header = Buffer.from(flat.subarray(at, at + 8));
    header.writeUInt32LE(body.length, 4);
    return { at, end, bytes: Buffer.concat([header, body]), removed, retained };
  }
  throw new Error('missing quest static data in the starting template');
}

module.exports = { TEMPLATE, CHANGE_OBJECT_EXTRA_LOCK, PLAYER_REF, read, locks, name, without, rewrite,
  hands, bareHands, handProblems, overrides, placedActors, movedDoors, refKey, stoppedQuestData, SAYS_NOTHING_A_PLUGIN_SAYS, PLAYER_BASE };

if (require.main === module) {
  const buf = fs.readFileSync(TEMPLATE);
  const save = read(buf);
  const found = locks(save);
  console.log(found.length + ' REFR change form(s) in the template carry a lock' +
    (found.length ? ': ' + found.map((f) => name(save, f)).join(', ') : ''));
  const held = handProblems(save);
  console.log(held.length ? 'the player is not bare: ' + held.join('; ') : 'the player\'s pack is empty, both graphs say nothing is in the right hand, and no hand slot is named');
  const list = require('./plugin-records.js').readList();
  const over = overrides(save, list.records);
  const quests = stoppedQuestData(save, list.records);
  console.log(quests.removed + ' saved quest references carry state over a record Thornswood changes');
  console.log(over.length + ' change form(s) carry state over a record Thornswood\'s plugins change' +
    (over.length ? ': ' + over.slice(0, 20).map((f) => name(save, f) + ' (0x' + (f.flags >>> 0).toString(16) + ')').join(', ') +
      (over.length > 20 ? ' and ' + (over.length - 20) + ' more' : '') : ''));
  const actors = placedActors(save);
  console.log(actors.length + ' placed actor(s) of the masters carry state of the saved game');
  const doors = movedDoors(save);
  console.log(doors.length + ' saved door(s) moved by the city plugins');
  const drop = [...new Set([...found, ...over, ...actors, ...doors])];
  const bad = drop.length > 0 || held.length > 0 || quests.removed > 0;
  if (process.argv.includes('--write')) {
    if (!bad) { console.log('nothing to write'); process.exit(0); }
    const replace = new Map();
    if (held.length) { const b = bareHands(save); replace.set(b.form, b.bytes); }
    const out = rewrite(save, drop, replace, quests);
    const again = read(out);
    if (locks(again).length || handProblems(again).length || overrides(again, list.records).length || placedActors(again).length ||
        movedDoors(again).length || stoppedQuestData(again, list.records).removed ||
        again.forms.length !== save.forms.length - drop.length) {
      throw new Error('the rewritten save does not read back as the template without them');
    }
    fs.writeFileSync(TEMPLATE, out);
    console.log('wrote ' + TEMPLATE + ' (' + again.forms.length + ' change forms, no lock, no placed actor\'s state, nothing over a ' +
      'record Thornswood\'s plugins change, the player\'s pack and graphs bare)');
    process.exit(0);
  }
  process.exit(bad ? 1 : 0);
}
