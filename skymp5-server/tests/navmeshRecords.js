'use strict';
// Thornswood #9718. The addon's index keeps IDs and locations. Lookups own
// their bytes even after the next mesh reuses the native unpacking space.
// Compare two addon builds in fresh processes on the same machine with:
// node --expose-gc navmeshRecords.js <addon.node> <scratch> --measure
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { deflateSync } = require('node:zlib');
const addon = require(path.resolve(process.argv[2]));
const fixture = fs.mkdtempSync(path.resolve(process.argv[3], 'navmesh-'));
const dataDir = path.join(fixture, 'data');
fs.mkdirSync(path.join(dataDir, 'scripts'), { recursive: true });
process.chdir(fixture);
const measure = process.argv[4] === '--measure';

function word(n) { const b = Buffer.alloc(2); b.writeUInt16LE(n); return b; }
function dword(n) { const b = Buffer.alloc(4); b.writeUInt32LE(n); return b; }
function field(type, data) {
  return Buffer.concat([Buffer.from(type), word(data.length), data]);
}
function record(type, id, flags, data) {
  return Buffer.concat([Buffer.from(type), dword(data.length), dword(flags),
    dword(id), dword(0), word(44), word(0), data]);
}
function group(type, rows) {
  const bytes = Buffer.concat(rows);
  return Buffer.concat([Buffer.from('GRUP'), dword(bytes.length + 24),
    Buffer.from(type), Buffer.alloc(12), bytes]);
}
function plugin(name, groups, count) {
  const header = Buffer.alloc(12);
  header.writeFloatLE(1.7);
  header.writeUInt32LE(count, 4);
  header.writeUInt32LE(0x2000, 8);
  const file = path.join(dataDir, name);
  fs.writeFileSync(file, Buffer.concat([
    record('TES4', 0, 0, field('HEDR', header)), ...groups
  ]));
  return file;
}
function geometry(world, cell, vertices = 0) {
  const bytes = Buffer.alloc(32 + vertices * 12);
  bytes.writeUInt32LE(12);
  bytes.writeUInt32LE(world, 8);
  bytes.writeUInt32LE(cell, 12);
  bytes.writeUInt32LE(vertices, 16);
  return bytes;
}
function mesh(bytes) {
  return Buffer.concat([field('EDID', Buffer.from('Mesh\0')), field('NVNM', bytes)]);
}
function compressed(fields) {
  return Buffer.concat([dword(fields.length), deflateSync(fields)]);
}

// Neither plugin has masters. The second's local 0x800 becomes 0x01000800.
const base = plugin('Base.esm', [group('MISC', [
  record('MISC', 0x800, 0x40000, compressed(field('EDID', Buffer.from('Token\0'))))
])], 1);
const interior = geometry(0, 0x800);
const exterior = mesh(geometry(0x801, 0xfffc0006)); // x = -4, y = 6
const meshes = [
  record('NAVM', 0x900, 0x40000, compressed(mesh(interior))),
  record('NAVM', 0x901, 0x40020, compressed(mesh(interior))), // deleted
  record('NAVM', 0x902, 0x40000, compressed(exterior)),
  record('NAVM', 0x903, 0, exterior)
];
const many = measure ? 2048 : 3;
const bulk = geometry(0, 0x802, measure ? 4096 : 2);
const fields = mesh(bulk);
const packed = compressed(fields);
for (let i = 0; i < many; i++) meshes.push(record('NAVM', 0x1000 + i, 0x40000, packed));
const places = plugin('Places.esp', [
  group('WRLD', [record('WRLD', 0x801, 0, field('EDID', Buffer.from('World\0')))]),
  group('NAVM', meshes)
], meshes.length + 1);
const server = new addon.ScampServer(JSON.stringify({ listenHost: '127.0.0.1', port: 0, maxPlayers: 1,
  offlineMode: true, logLevel: 'error', dataDir, npcEnabled: false, loadOrder: [base, places] }));
server._setSelf(server);
function rss() { if (measure && global.gc) global.gc(); return process.memoryUsage().rss; }
const before = rss();
const indexStart = performance.now();
server.prepareNpcLoad();
const indexMs = performance.now() - indexStart;
const indexed = rss();
const world = 0x01000801;
assert.deepEqual(server.getNavmeshRecords(0x01000800), [0x01000900]);
assert.deepEqual(server.getNavmeshRecords(world, [-4 * 4096, 6 * 4096, 0]), [0x01000902, 0x01000903]);
assert.deepEqual(server.getNavmeshRecords(world, [0, 0, 0]), []);
const first = server.lookupEspmRecordById(0x01000900);
const ids = server.getNavmeshRecords(0x01000802);
assert.equal(ids.length, many);
const lookupStart = performance.now();
for (const id of ids) {
  const { record } = server.lookupEspmRecordById(id);
  assert.equal(record.fields[1].data.length, bulk.length);
}
const lookupMs = performance.now() - lookupStart;
const lookedUp = rss();
assert.equal(first.record.editorId, 'Mesh');
assert.equal(first.toGlobalRecordId(0x800), 0x01000800);
assert.deepEqual(Buffer.from(first.record.fields[1].data), interior);
first.record.fields[1].data.fill(0);
assert.deepEqual(Buffer.from(server.lookupEspmRecordById(0x01000900).record.fields[1].data), interior);
assert.equal(server.lookupEspmRecordById(0x800).record.editorId, 'Token');
server.prepareNpcLoad();
assert.deepEqual(server.getNavmeshRecords(0x01000802), ids);
// Working set depends on allocator reuse. Report it without making a CI time
// or memory limit out of one machine's sample.
console.log(JSON.stringify({ bulkMeshes: many, expandedBytes: many * fields.length, indexMs, lookupMs,
  rssBeforeIndex: before, rssAfterIndex: indexed, rssAfterLookups: lookedUp }));
