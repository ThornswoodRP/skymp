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
//   node misc/thornswood/template-save.js            lists them, exits 1 if any
//   node misc/thornswood/template-save.js --write    writes the template without them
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
    if (width === 0) u8(); else if (width === 1) u16(); else u32();
    p += l1;
    const kind = ref >>> 22, index = ref & 0x3fffff;
    const formId = kind === 0 ? (index > 0 && index <= formIds.length ? formIds[index - 1] : null)
      : kind === 1 ? index : kind === 2 ? (0xff000000 | index) >>> 0 : null;
    forms.push({ at, end: p, flags, type: type & 0x3f, formId });
  }
  if (p !== table[5]) throw new Error('the change forms do not end where global data table 3 starts');
  return { flat, shotEnd, compressionAt, tableAt, forms, plugins };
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
  const flat = save.flat;
  const gone = new Set(drop);
  const parts = [];
  let cut = 0;
  const formsAt = flat.readUInt32LE(save.tableAt + 16);
  parts.push(flat.subarray(save.shotEnd, formsAt));
  for (const f of save.forms) {
    if (gone.has(f)) { cut += f.end - f.at; continue; }
    parts.push(flat.subarray(f.at, f.end));
  }
  const lastForm = save.forms.length ? save.forms[save.forms.length - 1].end : formsAt;
  parts.push(flat.subarray(lastForm));
  const body = Buffer.concat(parts);
  // Offsets are of the flattened save; the table sits inside the body.
  const t = save.tableAt - save.shotEnd;
  const fix = (i, d) => body.writeUInt32LE(body.readUInt32LE(t + 4 * i) - d, t + 4 * i);
  const g3 = body.readUInt32LE(t + 20);
  fix(0, cut); // form id array
  fix(1, cut); // unknown table 3
  fix(5, cut); // global data table 3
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

module.exports = { TEMPLATE, CHANGE_OBJECT_EXTRA_LOCK, read, locks, name, without };

if (require.main === module) {
  const buf = fs.readFileSync(TEMPLATE);
  const save = read(buf);
  const found = locks(save);
  console.log(found.length + ' REFR change form(s) in the template carry a lock' +
    (found.length ? ': ' + found.map((f) => name(save, f)).join(', ') : ''));
  if (process.argv.includes('--write')) {
    if (!found.length) { console.log('nothing to write'); process.exit(0); }
    const out = without(save, found);
    const again = read(out);
    if (locks(again).length || again.forms.length !== save.forms.length - found.length) {
      throw new Error('the rewritten save does not read back as the template without them');
    }
    fs.writeFileSync(TEMPLATE, out);
    console.log('wrote ' + TEMPLATE + ' without them (' + again.forms.length + ' change forms left)');
    process.exit(0);
  }
  process.exit(found.length ? 1 : 0);
}
