// test-game-year.js
//
//     node skymp5-client/test-game-year.js
//
// Thornswood's 4E 205 date in 2026, advanced each real year (#8043).
// The game calendar and its map use the same Skyrim globals. And the day of
// the week (#4661): the game takes it from the Calendar's whole days, which
// sp.setCalendarDaysPassed sets, modulo 7, Sundas first. And the clock it all
// comes from (#9083): the server's, sent as the game connects, counted on by
// elapsed time, never the PC's own clock.
//
// WHAT THIS RUNS. The real timeService.ts, with its TypeScript types taken off
// (node's own module.stripTypeScriptTypes, Node 22.13 or newer, or the
// typescript package when it is installed), over a stand-in game whose
// calendar globals record what they are set to, at a server clock turned by
// hand, while the PC's own clock (Date.now) is years off.
//
// Run it against the code before the change with TIMESERVICE=<that file>: the
// year cases fail there, and the day of the week cases fail before #4661.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const TIMESERVICE = process.env.TIMESERVICE ||
  path.join(ROOT, 'src', 'services', 'services', 'timeService.ts');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) {
    pass++;
    console.log('PASS  ' + what);
  } else {
    fail++;
    console.log('FAIL  ' + what);
  }
}

// TypeScript to JavaScript, types only, as test-update-churn.js does it.
function stripTypes(src) {
  const mod = require('module');
  if (typeof mod.stripTypeScriptTypes === 'function') {
    const warn = process.emitWarning;
    process.emitWarning = function () { };
    try {
      return mod.stripTypeScriptTypes(src, { mode: 'transform' });
    } finally {
      process.emitWarning = warn;
    }
  }
  let ts = null;
  try { ts = require('typescript'); } catch (e) { ts = null; }
  if (ts && typeof ts.transpileModule === 'function') {
    return ts.transpileModule(src, {
      compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext },
    }).outputText;
  }
  throw new Error('needs Node 22.13 or newer, or the typescript package (yarn install here)');
}

function load(file, stubs) {
  let js = stripTypes(fs.readFileSync(file, 'utf8').split('\r').join(''));
  js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, function (m, names, from) {
    const list = names.split(',').map(function (n) { return n.trim(); }).filter(Boolean)
      .map(function (n) { return n.replace(/^type\s+/, '').replace(/\s+as\s+/, ': '); });
    return 'const { ' + list.join(', ') + ' } = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

// Include elapsed days to check that date correction leaves them alone (#4661).
function rig(hoursOffset, initial) {
  const globals = Object.assign({ 0x35: 0, 0x36: 0, 0x37: 0, 0x38: 0, 0x39: 12345.5, 0x3a: 20 }, initial);
  const writes = [];
  const calendarDays = [];
  const sp = {
    settings: { 'skymp5-client': hoursOffset === undefined ? {} : { hoursOffset: hoursOffset } },
    Game: { getFormEx: function (id) { return Object.prototype.hasOwnProperty.call(globals, id) ? { id: id } : null; } },
    // The Calendar as SkyrimSE.exe keeps it (#4661): its whole days, and the
    // GameDaysPassed global it writes from them and the hour.
    setCalendarDaysPassed: function (w) {
      calendarDays.push(w);
      globals[0x39] = w + globals[0x38] / 24;
    },
    GlobalVariable: {
      from: function (f) {
        if (!f) { return null; }
        return {
          getValue: function () { return globals[f.id]; },
          setValue: function (v) { writes.push(f.id); globals[f.id] = v; },
        };
      },
    },
  };
  let onUpdate = null;
  let onGameClock = null;
  const controller = {
    on: function (ev, fn) { if (ev === 'update') { onUpdate = fn; } },
    emitter: { on: function (ev, fn) { if (ev === 'gameClockMessage') { onGameClock = fn; } } },
  };
  const mod = load(TIMESERVICE, { './clientListener': { ClientListener: class { } } });
  const service = new mod.TimeService(sp, controller);
  // The game's clock that only counts on (performance.now), and the PC's
  // own clock, set wrong on purpose: neither may give the hour (#9083).
  let monotonic = 1000;
  let pcClock = Date.parse('2031-03-03T03:03:03Z');
  function inGame(fn) {
    const realNow = Date.now;
    const realPerf = Object.getOwnPropertyDescriptor(globalThis, 'performance');
    Date.now = function () { return pcClock; };
    Object.defineProperty(globalThis, 'performance', {
      configurable: true, writable: true, value: { now: function () { return monotonic; } },
    });
    try {
      return fn();
    } finally {
      Date.now = realNow;
      if (realPerf) { Object.defineProperty(globalThis, 'performance', realPerf); } else { delete globalThis.performance; }
    }
  }
  const r = {
    globals: globals,
    writes: writes,
    calendarDays: calendarDays,
    listensForClock: function () { return typeof onGameClock === 'function'; },
    // The server's clock arrives, reading the given UTC time.
    clock: function (iso, rate) {
      if (onGameClock) { inGame(function () { onGameClock({ message: { t: 36, unixMs: Date.parse(iso), rate:rate } }); }); }
      return r;
    },
    // Time passes in the game; the PC clock may jump anywhere meanwhile.
    pass: function (ms, newPcClock) {
      monotonic += ms;
      if (newPcClock !== undefined) { pcClock = Date.parse(newPcClock); }
      return r;
    },
    // One update, as the game would run it.
    update: function () {
      inGame(function () {
        service.lastTimeUpd = 0;
        onUpdate();
      });
      return globals;
    },
    getTime: function () { return inGame(function () { return service.getTime(); }); },
    // The server's clock reads the given UTC time, then one update.
    at: function (iso) {
      return r.clock(iso).update();
    },
  };
  return r;
}

let r = null;
try { r = rig(); } catch (e) { console.log('could not load timeService.ts: ' + e); }
yes('timeService.ts loads and listens for update', !!r);
yes('timeService.ts listens for the server clock (#9083)', !!r && r.listensForClock());

if (r) {
  const g = r.at('2026-10-26T15:46:00Z');
  yes('26 October 2026 is the 26th of Frostfall, 4E 205',
    g[0x37] === 26 && g[0x36] === 9 && g[0x35] === 205);
  yes('the hour is the real one in UTC', Math.abs(g[0x38] - (15 + 46 / 60)) < 1e-9);

  const n = rig().at('2027-01-01T00:30:00Z');
  yes('the year turns with the real year: 1 January 2027 is the 1st of Morning Star, 4E 206',
    n[0x37] === 1 && n[0x36] === 0 && n[0x35] === 206);

  const e = rig().at('2026-12-31T23:59:00Z');
  yes('the last minute of 2026 is still 4E 205, the 31st of Evening Star',
    e[0x37] === 31 && e[0x36] === 11 && e[0x35] === 205);

  // hoursOffset moves the whole date, so a server that sets one has the year
  // turn at its own midnight, with the day and the month.
  const o = rig(2).at('2026-12-31T23:00:00Z');
  yes('an hoursOffset of 2 turns the year with the day: 23:00 UTC on 31 December is 4E 206',
    o[0x37] === 1 && o[0x36] === 0 && o[0x35] === 206);

  // An already matching hour must not keep a saved world's old date (#4661).
  const hour = 12 + 34 / 60;
  const matching = rig(0, { 0x38: hour, 0x37: 1, 0x36: 0, 0x35: 252 });
  const m = matching.at('2026-11-26T12:34:00Z');
  yes('a matching hour still corrects a date saved under the old year anchor',
    m[0x37] === 26 && m[0x36] === 10 && m[0x35] === 205);
  yes('matching-hour date correction leaves the hour alone',
    !matching.writes.includes(0x38));
  yes('the elapsed days go through the Calendar, never the GameDaysPassed global alone (#4661)',
    !matching.writes.includes(0x39) && JSON.stringify(matching.calendarDays) === '[333]');

  for (const seconds of [-30, 30]) {
    const drift = rig(0, { 0x38: hour + seconds / 3600, 0x37: 25, 0x36: 10, 0x35: 205 });
    const d = drift.at('2026-11-26T12:34:00Z');
    yes('sub-minute hour drift still corrects the day: ' + seconds,
      d[0x37] === 26);
    yes('sub-minute drift keeps the hour threshold and TimeScale direction: ' + seconds,
      d[0x38] === hour + seconds / 3600 && !drift.writes.includes(0x38) &&
      d[0x3a] === (seconds > 0 ? 0.6 : 1.2));
    yes('sub-minute correction writes no already-correct month or year: ' + seconds,
      !drift.writes.includes(0x36) && !drift.writes.includes(0x35));
  }

  const midnight = rig(0, { 0x38: 0, 0x37: 26, 0x36: 10, 0x35: 205 }).at('2026-11-27T00:00:00Z');
  yes('midnight corrects the previous day even when the hour is already zero',
    midnight[0x37] === 27 && midnight[0x36] === 10 && midnight[0x35] === 205);
  const newYear = rig(0, { 0x38: 0, 0x37: 31, 0x36: 11, 0x35: 205 }).at('2027-01-01T00:00:00Z');
  yes('midnight at new year corrects all three date fields with a matching hour',
    newYear[0x37] === 1 && newYear[0x36] === 0 && newYear[0x35] === 206);
  const offset = rig(2, { 0x38: 1, 0x37: 31, 0x36: 11, 0x35: 205 }).at('2026-12-31T23:00:00Z');
  yes('matching-hour correction uses the existing offset across the year boundary',
    offset[0x37] === 1 && offset[0x36] === 0 && offset[0x35] === 206);

  const correct = rig(0, { 0x38: hour, 0x37: 26, 0x36: 10, 0x35: 205, 0x39: 333 + hour / 24 });
  correct.at('2026-11-26T12:34:00Z');
  yes('an already-correct calendar writes only the existing TimeScale adjustment',
    JSON.stringify(correct.writes) === JSON.stringify([0x3a]) && correct.globals[0x3a] === 1.2 &&
    correct.calendarDays.length === 0);

  // ---------------------------------------------------- the day of the week
  // As GetDayOfWeek (Address Library id 36306) reads it: the whole part of
  // GameDaysPassed, modulo 7, 0 Sundas to 6 Loredas.
  const DAYS = ['Sundas', 'Morndas', 'Tirdas', 'Middas', 'Turdas', 'Fredas', 'Loredas'];
  const weekday = function (g) { return DAYS[Math.trunc(g[0x39]) % 7]; };

  // Two worlds loaded from saves with different day counts (the template
  // save's, and one that crossed midnight on its own) show the same day.
  const a = rig(0, { 0x39: 1.4 }).at('2026-12-07T11:46:00Z');
  const b = rig(0, { 0x39: 12345.9 }).at('2026-12-07T11:46:00Z');
  yes('two worlds with different saved day counts get the same whole days',
    Math.trunc(a[0x39]) === Math.trunc(b[0x39]));
  yes('Monday 7 December 2026 is a Morndas for both', weekday(a) === 'Morndas' && weekday(b) === 'Morndas');
  yes('GameDaysPassed keeps the hour as its part of a day',
    Math.abs(a[0x39] - (344 + (11 + 46 / 60) / 24)) < 1e-9);

  const week = [['2026-12-06T12:00:00Z', 'Sundas'], ['2026-12-08T12:00:00Z', 'Tirdas'],
    ['2026-12-09T12:00:00Z', 'Middas'], ['2026-12-10T12:00:00Z', 'Turdas'],
    ['2026-12-11T12:00:00Z', 'Fredas'], ['2026-12-12T12:00:00Z', 'Loredas'],
    ['2025-12-28T00:00:00Z', 'Sundas'], ['2027-01-01T00:30:00Z', 'Fredas'],
    ['2036-02-29T23:59:00Z', 'Fredas']];
  for (const [iso, name] of week) {
    yes(iso + ' is ' + name, weekday(rig().at(iso)) === name &&
      DAYS[new Date(iso).getUTCDay()] === name);
  }

  // Midnight: the game's hour is still before 24 when the real day turns, so
  // its own Calendar never added the day. The clock turns it.
  const late = rig(0, { 0x38: 23 + 59.9 / 60, 0x37: 6, 0x36: 11, 0x35: 205, 0x39: 343 + (23 + 59.9 / 60) / 24 });
  const after = late.at('2026-12-07T00:00:05Z');
  yes('just after midnight the world is on the new day of the week', weekday(after) === 'Morndas' &&
    after[0x37] === 7 && JSON.stringify(late.calendarDays) === '[344]');

  // The game ran its own hour past 24 a moment before the real midnight, and
  // added a day: the clock puts it back on the real day.
  const early = rig(0, { 0x38: 0.001, 0x37: 7, 0x36: 11, 0x35: 205, 0x39: 344 + 0.001 / 24 });
  const before = early.at('2026-12-06T23:59:58Z');
  yes('a game a moment ahead of midnight goes back to the real day of the week',
    weekday(before) === 'Sundas' && before[0x37] === 6 && JSON.stringify(early.calendarDays) === '[343]');

  // hoursOffset moves the day of the week with the date.
  const shifted = rig(2).at('2026-12-06T23:00:00Z');
  yes('an hoursOffset of 2 turns the day of the week with the date',
    weekday(shifted) === 'Morndas' && shifted[0x37] === 7);

  // ------------------------------------------- the server's clock (#9083)
  // Every case above ran with the PC clock on 3 March 2031. Two PCs whose
  // clocks are hours apart show the server's hour.
  const pcAhead = rig(0, { 0x38: 3 });
  pcAhead.pass(0, '2026-11-26T19:34:00Z');
  const pcBehind = rig(0, { 0x38: 3 });
  pcBehind.pass(0, '2026-11-26T05:34:00Z');
  const ah = pcAhead.at('2026-11-26T12:34:00Z');
  const bh = pcBehind.at('2026-11-26T12:34:00Z');
  yes('two PCs whose clocks are 14 hours apart both show the server hour, 12:34 UTC',
    Math.abs(ah[0x38] - hour) < 1e-9 && Math.abs(bh[0x38] - hour) < 1e-9 &&
    ah[0x37] === 26 && bh[0x37] === 26);

  // Before the server's clock arrives there is no hour to set.
  const waiting = rig(0, { 0x38: 7.25 });
  const w = waiting.update();
  yes('with no server clock yet nothing is written and there is no time',
    waiting.writes.length === 0 && waiting.calendarDays.length === 0 &&
    w[0x38] === 7.25 && waiting.getTime() === null);

  // The game counts on from the server's clock by elapsed time, even when
  // the PC clock is changed back meanwhile.
  const counting = rig(0, { 0x38: 3 });
  counting.at('2026-11-26T12:00:00Z');
  const later = counting.pass(90 * 60 * 1000, '2020-01-01T00:00:00Z').update();
  yes('90 minutes on the game\'s own counter is 13:30, whatever the PC clock does',
    Math.abs(later[0x38] - 13.5) < 1e-9 && later[0x37] === 26);
  const nextDay = counting.pass(11 * 60 * 60 * 1000).update();
  yes('counting on past midnight turns the date and the day of the week',
    nextDay[0x37] === 27 && weekday(nextDay) === DAYS[new Date('2026-11-27T00:30:00Z').getUTCDay()] &&
    Math.abs(nextDay[0x38] - 0.5) < 1e-9);

  // A clock sent again, at a new connection, replaces the old one.
  const again = rig(0, { 0x38: 3 });
  again.at('2026-11-26T12:00:00Z');
  const re = again.pass(10 * 60 * 1000).clock('2026-11-26T18:00:00Z').update();
  yes('a second server clock replaces the first', Math.abs(re[0x38] - 18) < 1e-9);
  const tm = again.getTime();
  yes('getTime gives the server hour for loading the world',
    tm !== null && Math.abs(tm.newGameHourValue - 18) < 1e-9);
}

const realm = rig(0, {0x38: 3});
realm.clock('2026-12-31T23:50:00Z', 20).update();
const fast=realm.pass(60000).update();
yes('realm rate advances the game calendar and hour across midnight',fast[0x37]===1&&fast[0x35]===206&&Math.abs(fast[0x38]-1/6)<1e-9&&Math.abs(fast[0x3a]-24)<1e-6);
realm.clock('2027-01-01T08:00:00Z', 2).update();
yes('connected client accepts live hour and rate changes',Math.abs(realm.pass(60000).getTime().newGameHourValue-(8+2/60))<1e-9);
realm.clock('2027-01-01T12:00:00Z',0);
yes('invalid server rate does not replace its previous anchor',Math.abs(realm.getTime().newGameHourValue-(8+2/60))<1e-9);

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
