'use strict';
// misc/thornswood/plugin-records.js
//
// The records of Skyrim's five masters that Thornswood's own plugins change
// (Thornswood #7515, #8365), kept beside the template save so the template
// can be held to them: misc/thornswood/thornswood-plugin-records.txt.gz.
//
// WHY. Every starting save is built from skyrim-platform's assets/template.ess
// (LoadGame.cpp), a new game of the base game with only the five masters
// loaded. A change form in a save is applied over the plugins: where it says a
// reference's flags, position, actor base or pack changed, or a quest is
// running, or a cell's flags, the game takes the save's word, not the last
// plugin's. Thornswood's plugins change tens of thousands of the masters'
// records (Thornswood-Last.esp turns cut actors and floor items off, unlocks
// doors and stops the base game's quests; Thornswood-Content.esp places and
// changes others), and the template, written by a game that never loaded
// them, saved the base game's state for some of them. That is the class of
// the 63 locked town doors (Thornswood #7510): the save's lock won over the
// plugin.
//
// Which records the plugins change. Thornswood-Content.esp is in the
// Thornswood repository (game/content). Thornswood-Last.esp is never handed
// on; its recipe is (game/data/last-plugin.recipe, scripts/mods/last_recipe.py
// in the Thornswood repository). The recipe writes every record header itself,
// as its own LIT bytes, right before the step that names the record it copies
// from (REC); a record copied from the same source record as the one before
// it gets no REC of its own, so its header is the one in the LIT run before
// the record's first copy. The count read is held to the recipe's own count of
// records in game/data/last-plugin.json, so a header missed or one too many
// stops the read.
//
//   node misc/thornswood/plugin-records.js                   what the kept list holds
//   node misc/thornswood/plugin-records.js --write <Thornswood checkout>
//                                                             reads its content build again and writes the list
//
// The list holds records of Skyrim.esm, Update.esm, Dawnguard.esm,
// HearthFires.esm and Dragonborn.esm only, of every type: the template lists
// those five and no other plugin, so no other plugin's record can have a
// change form in it. Thornswood's own checks read each content build the same
// way (readCheckout) and hold the pinned template to it (Thornswood #8366).
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
const crypto = require('crypto');

const LIST = path.join(__dirname, 'thornswood-plugin-records.txt.gz');
const MASTERS = ['Skyrim.esm', 'Update.esm', 'Dawnguard.esm', 'HearthFires.esm', 'Dragonborn.esm'];
// Every record type Thornswood-Last.esp writes, to tell a header in a LIT run
// from other bytes (the count check below catches one that is not here).
const TAGS = new Set(['REFR', 'ACHR', 'CELL', 'WRLD', 'QUST', 'COBJ', 'LCTN', 'HDPT', 'RACE', 'ALCH',
  'ACTI', 'NPC_', 'CONT', 'FURN', 'MISC', 'FLOR', 'LVLN', 'LVLI', 'DOOR', 'STAT', 'NAVM', 'LAND']);
const LIT = 0, REC = 1, CPY = 2, STR = 3;

function key(id, plugin) {
  return (id & 0xffffff).toString(16) + ':' + plugin.toLowerCase();
}

function sha256(b) {
  return crypto.createHash('sha256').update(b).digest('hex');
}

// The masters a plugin's TES4 header lists, in order.
function mastersOf(tes4) {
  const end = 24 + tes4.readUInt32LE(4);
  const out = [];
  for (let p = 24; p < end;) {
    const tag = tes4.toString('latin1', p, p + 4);
    const n = tes4.readUInt16LE(p + 4);
    if (tag === 'MAST') out.push(tes4.toString('latin1', p + 6, p + 6 + n - 1));
    p += 6 + n;
  }
  return out;
}

// {tag, flags, formId} of every record header in a plugin's bytes.
function pluginHeaders(b) {
  const out = [];
  let p = 24 + b.readUInt32LE(4);
  while (p < b.length) {
    const tag = b.toString('latin1', p, p + 4);
    if (tag === 'GRUP') { p += 24; continue; }
    const size = b.readUInt32LE(p + 4);
    out.push({ tag, flags: b.readUInt32LE(p + 8), formId: b.readUInt32LE(p + 12) });
    p += 24 + size;
  }
  return { masters: mastersOf(b), headers: out };
}

// The same for a Thornswood-Last.esp recipe, read from its steps alone.
function recipeHeaders(r) {
  let p = 0;
  const byte = () => { if (p >= r.length) throw new Error('the recipe ends inside a step'); return r[p++]; };
  const varint = () => {
    let n = 0, mul = 1;
    for (;;) { const b = byte(); n += (b & 0x7f) * mul; if (!(b & 0x80)) return n; mul *= 128; }
  };
  if (r.toString('latin1', 0, 5) !== 'TSLR\x01') throw new Error('not a version 1 Thornswood-Last.esp recipe');
  p = 5 + 4 + 32;
  for (let n = varint(), i = 0; i < n; i++) { byte(); const len = varint(); p += len; varint(); p += 32; }
  let tes4 = null, lit = null;
  const out = [];
  const header = (h) => ({ tag: h.toString('latin1', 0, 4), flags: h.readUInt32LE(8), formId: h.readUInt32LE(12) });
  while (p < r.length) {
    const op = byte();
    if (op === LIT) {
      const n = varint();
      lit = r.subarray(p, p + n);
      p += n;
      if (!tes4) tes4 = lit;
      continue;
    }
    if (op === REC) {
      varint(); varint();
      if (!lit || lit.length < 24) throw new Error('a record step with no header before it at byte ' + p);
      out.push(header(lit.subarray(lit.length - 24)));
    } else if (op === CPY || op === STR) {
      varint(); varint();
      // A record copied from the source record the one before it was: its
      // header ends this LIT run, or sits in it before an added subrecord.
      if (lit) {
        for (let i = 0; i + 24 <= lit.length; i++) {
          if (TAGS.has(lit.toString('latin1', i, i + 4)) && lit.readUInt32LE(i + 4) > 0 &&
              lit.readUInt32LE(i + 4) < 0x1000000) {
            out.push(header(lit.subarray(i, i + 24)));
            break;
          }
        }
      }
    } else {
      throw new Error('a step of kind ' + op + ' in the recipe');
    }
    lit = null;
  }
  return { masters: mastersOf(tes4), headers: out };
}

// "hex:plugin" of every record of the five masters a plugin writes.
function ofMasters(name, read) {
  const out = [];
  for (const h of read.headers) {
    const top = h.formId >>> 24;
    const owner = top < read.masters.length ? read.masters[top] : name;
    if (MASTERS.some((m) => m.toLowerCase() === owner.toLowerCase())) out.push(key(h.formId, owner));
  }
  return out;
}

// The kept list: {from: [lines saying what it was read from], records: Set of keys}.
function readList(file) {
  const text = zlib.gunzipSync(fs.readFileSync(file || LIST)).toString('utf8');
  const from = [], records = new Set();
  for (const line of text.split('\n')) {
    if (!line) continue;
    if (line.startsWith('#')) { from.push(line.slice(1).trim()); continue; }
    const [plugin, ids] = line.split('\t');
    for (const id of ids.split(' ')) records.add(id + ':' + plugin.toLowerCase());
  }
  return { from, records };
}

// {from, records} read from a Thornswood checkout whose content build is laid.
function readCheckout(checkout) {
  const recipeFile = path.join(checkout, 'game', 'data', 'last-plugin.recipe');
  const tableFile = path.join(checkout, 'game', 'data', 'last-plugin.json');
  const contentDir = path.join(checkout, 'game', 'content');
  const recipe = fs.readFileSync(recipeFile);
  const table = JSON.parse(fs.readFileSync(tableFile, 'utf8'));
  if (table.recipe.sha256 !== sha256(recipe)) {
    throw new Error('game/data/last-plugin.json describes another recipe than game/data/last-plugin.recipe');
  }
  const last = recipeHeaders(recipe);
  if (last.headers.length !== table.recipe.records) {
    throw new Error('read ' + last.headers.length + ' record headers from the recipe, and it writes ' +
      table.recipe.records + ' records');
  }
  const from = ['Thornswood-Last.esp recipe ' + table.recipe.sha256 + ', ' + last.headers.length + ' records'];
  const keys = new Set(ofMasters(table.plugin.name, last));
  for (const name of fs.readdirSync(contentDir).sort()) {
    if (!/\.es[pml]$/i.test(name)) continue;
    const b = fs.readFileSync(path.join(contentDir, name));
    const read = pluginHeaders(b);
    from.push(name + ' ' + sha256(b) + ', ' + read.headers.length + ' records');
    for (const k of ofMasters(name, read)) keys.add(k);
  }
  return { from, records: keys };
}

function writeList(checkout) {
  const { from, records: keys } = readCheckout(checkout);
  const lines = from.map((l) => '# ' + l);
  for (const m of MASTERS) {
    const ids = [...keys].filter((k) => k.endsWith(':' + m.toLowerCase()))
      .map((k) => parseInt(k, 16)).sort((a, b) => a - b).map((n) => n.toString(16));
    if (ids.length) lines.push(m + '\t' + ids.join(' '));
  }
  fs.writeFileSync(LIST, zlib.gzipSync(Buffer.from(lines.join('\n') + '\n', 'utf8'), { level: 9 }));
  return { from, count: keys.size };
}

module.exports = { LIST, MASTERS, key, readList, readCheckout, writeList, recipeHeaders, pluginHeaders };

if (require.main === module) {
  const at = process.argv.indexOf('--write');
  if (at >= 0) {
    if (!process.argv[at + 1]) { console.log('usage: --write <Thornswood checkout with its content build laid>'); process.exit(2); }
    const w = writeList(process.argv[at + 1]);
    console.log('wrote ' + LIST + ': ' + w.count + ' records, from');
    for (const l of w.from) console.log('  ' + l);
    process.exit(0);
  }
  const list = readList();
  console.log(list.records.size + ' records of the five masters that Thornswood\'s plugins change, read from');
  for (const l of list.from) console.log('  ' + l);
}
