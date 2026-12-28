// test-9918-magic-hits.js
//
//     node skymp5-client/test-9918-magic-hits.js
//
// Thornswood #9918 and #9591. Which hits of a spell or a staff this client
// tells the server about. An area spell was reported for the first one it
// caught and nobody else, and a staff's bolt was never reported.
//
// WHAT THIS RUNS. The real services/hitService.ts, its types taken off by the
// typescript package or node, over a stand-in Skyrim Platform, fed the hit
// events as the game raises them: for one landing, one for each effect on
// each target and one more for the projectile, all in the same moment.
//
// Checks 9 to 12 are Thornswood #10192: an arrow a server NPC shot at me is
// told by my game, and nobody else's. Checks 13 to 15 are Thornswood #10535:
// a spell that reached a ward. Checks 16 to 18 are Thornswood #10536: a spell a
// server NPC cast at me.
//
// HITSERVICE=<file> runs it against another copy; against the code before the
// change, checks 1, 3, 5, 6 and 7 fail.
'use strict';

const fs = require('fs');
const path = require('path');

const FILE = process.env.HITSERVICE || path.join(__dirname, 'src', 'services', 'services', 'hitService.ts');

let failed = 0;
function same(what, got, want) {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  if (!ok) { failed++; }
  console.log((ok ? 'PASS  ' : 'FAIL  ') + what + (ok ? '' : ': got ' + JSON.stringify(got)));
}

function toJs(src) {
  let ts = null;
  try { ts = require('typescript'); } catch (e) { }
  if (ts) {
    return ts.transpileModule(src, { compilerOptions: { module: 'commonjs', target: 'es2020', isolatedModules: true } }).outputText;
  }
  const js = require('module').stripTypeScriptTypes(src, { mode: 'transform' });
  return js.replace(/^import \{([^}]*)\} from ("[^"]*");$/gm, 'const {$1} = require($2);')
    .replace(/export class (\w+)/, 'exports.$1 = class $1');
}

const FormType = { Static: 34, MovableStatic: 36 };
const WeaponType = { Sword: 1, Bow: 7, Staff: 8, Crossbow: 9 };
const modules = {
  skyrimPlatform: { FormType, WeaponType, storage: {} },
  '../../view/worldViewMisc': {
    localIdToRemoteId: (id) => id,
    getViewFromStorage: () => ({ isServerNpcCopy: (id) => id === 0xff000200 }),
  },
  './clientListener': { ClientListener: class { } },
  '../../messages': { MsgType: { OnHit: 'OnHit' } },
  '../messages/hitMessage': {},
};
const mod = { exports: {} };
new Function('require', 'exports', 'module', toJs(fs.readFileSync(FILE, 'utf8')))(
  (name) => {
    if (!modules[name]) { throw new Error('no stand-in for ' + name); }
    return modules[name];
  }, mod.exports, mod);

let now = 1000000;
Date.now = () => now;

const form = (kind, id, more) => Object.assign({ kind, getFormID: () => id }, more);
const from = (kind) => ({ from: (f) => (f && f.kind === kind ? f : null) });
const actor = (id, right, left) => form('actor', id, {
  getBaseObject: () => ({ getType: () => 43 }),
  getEquippedWeapon: (leftHand) => (leftHand ? left : right) || null,
});

const fireball = form('spell', 0x1c789);
const frostbite = form('spell', 0x2b96b);
const sword = form('weapon', 0x12eb7, { getWeaponType: () => WeaponType.Sword, getEnchantment: () => null });
const staffBolt = form('enchantment', 0xbe11f);
const swordFire = form('enchantment', 0x49bb7);
const staff = form('weapon', 0x29b7a, { getWeaponType: () => WeaponType.Staff, getEnchantment: () => staffBolt });
const fireSword = form('weapon', 0x139b0, { getWeaponType: () => WeaponType.Sword, getEnchantment: () => swordFire });
const wolves = [1, 2, 3].map((n) => actor(0xff000100 + n));

// What the server is told of `events`, as [target, source] pairs.
function told(...events) {
  const sent = [];
  let hear = null;
  let hearWard = null;
  new mod.exports.HitService({
    Weapon: from('weapon'), Spell: from('spell'), Scroll: from('scroll'),
    Enchantment: from('enchantment'), Actor: from('actor'),
    hooks: { sendAnimationEvent: { add: () => { } } },
  }, {
    on: (name, f) => { if (name === 'hit') { hear = f; } if (name === 'wardHit') { hearWard = f; } },
    emitter: { emit: (name, e) => { if (name === 'sendMessage') { sent.push(e.message.data); } } },
  });
  for (const [aggressor, target, source, later, projectile, isBashAttack] of events) {
    if (later === 'ward') {
      hearWard({ caster: aggressor, target, spell: source, status: 1 });
      continue;
    }
    now += later || 0;
    hear({ aggressor, target, source, projectile: projectile || null, isBashAttack: !!isBashAttack });
  }
  return sent.map((d) => [d.target, d.source]);
}

const me = actor(0x14, sword);
const hits = (source, ...targets) => targets.map((t) => [t.getFormID(), source.getFormID()]);

same('1. a fireball that catches three wolves is told for all three, once each',
  told(...wolves.flatMap((w) => [[me, w, fireball], [me, w, fireball]]), [me, wolves[0], fireball]),
  hits(fireball, ...wolves));
same('2. the next fireball on the same wolf is told again',
  told([me, wolves[0], fireball], [me, wolves[0], fireball, 100]),
  hits(fireball, wolves[0], wolves[0]));
same('3. two different spells landing on one wolf together are both told',
  told([me, wolves[0], fireball], [me, wolves[0], frostbite]),
  hits(fireball, wolves[0]).concat(hits(frostbite, wolves[0])));
same('4. sword blows are never taken for repeats',
  told([me, wolves[0], sword], [me, wolves[0], sword]), hits(sword, wolves[0], wolves[0]));
same('5. the bolt of a staff in the right hand is told, once',
  told([actor(0x14, staff), wolves[0], staffBolt], [actor(0x14, staff), wolves[0], staffBolt]),
  hits(staffBolt, wolves[0]));
same('6. the bolt of a staff in the left hand is told',
  told([actor(0x14, sword, staff), wolves[0], staffBolt]), hits(staffBolt, wolves[0]));
same('7. a staff whose bolt catches three wolves is told for all three',
  told(...wolves.map((w) => [actor(0x14, staff), w, staffBolt])), hits(staffBolt, ...wolves));
same('8. no staff in hand, or the enchantment of a sword: nothing is told',
  told([me, wolves[0], staffBolt], [actor(0x14, fireSword), wolves[0], swordFire]), []);

const bow = form('weapon', 0x302ca, { getWeaponType: () => WeaponType.Bow, getEnchantment: () => null });
const arrow = form('projectile', 0x34181);
const archer = actor(0xff000200, bow);
const notServers = actor(0xff000201, bow);
same('9. an arrow a server NPC shot at me is told',
  told([archer, me, bow, 0, arrow]), hits(bow, me));
same('10. one that hit somebody else on my screen is not mine to tell',
  told([archer, wolves[0], bow, 0, arrow]), []);
same('11. a server NPC\'s bash or sword is the server\'s own to deal',
  told([archer, me, bow, 0, null, true], [archer, me, sword]), []);
same('12. nor is an arrow of a copy the server does not run and this game does not host',
  told([notServers, me, bow, 0, arrow]), []);

// Thornswood #10535. My game raises this for a spell that reached a ward.
same('13. a spell a ward swallowed is told, though nobody was hit',
  told([me, wolves[0], fireball, 'ward']), hits(fireball, wolves[0]));
same('14. one the game reports as a hit too is told once',
  told([me, wolves[0], fireball, 'ward'], [me, wolves[0], fireball]), hits(fireball, wolves[0]));
same('15. a spell somebody else cast is theirs to tell',
  told([notServers, me, fireball, 'ward']), []);

// Thornswood #10536.
same('16. a spell a server NPC cast at me is told once, also one my ward swallowed',
  told([archer, me, fireball], [archer, me, fireball, 0, arrow], [archer, me, frostbite, 'ward']),
  hits(fireball, me).concat(hits(frostbite, me)));
same('17. and so is the bolt of its staff',
  told([actor(0xff000200, staff), me, staffBolt]), hits(staffBolt, me));
same('18. one that hit somebody else on my screen is not mine to tell, nor what a sword is enchanted with',
  told([archer, wolves[0], fireball], [actor(0xff000200, fireSword), me, swordFire]), []);

console.log(failed ? failed + ' failed' : 'all passed');
process.exit(failed ? 1 : 0);
