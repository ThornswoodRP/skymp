// test-9073-sp3-arrays.js
//
//     node skymp5-client/test-9073-sp3-arrays.js
//
// Thornswood #9073 (upstream SkyMP 2489). A native that returns an array of
// game objects (Quest's getAliases, Actor's getFactions) threw "ctor is not a
// constructor": the platform's JavaScript layer (skyrim-platform's
// assets/sp3.js, wrapObject) took the whole array for one object and looked
// up a class by the array's type, which had none.
//
// WHAT THIS RUNS. The real sp3.js, over a stand-in of the backend it is given
// (Sp3Api.cpp): a few classes, their base classes, and function
// implementations that answer as the C++ side now does. An object carries
// _sp3ObjectType, the type it is (Sp3NativeValueCasts.cpp
// NativeObjectToJsObject), and a returned array carries the element type
// (Sp3Api.cpp, VmProvider.cpp MakeValueType).
//
// What it checks:
//   1. an array of objects comes back as an array, each element of its class;
//   2. an element whose own type the platform has no class for (a script
//      attached to it) gets the array's element type;
//   3. an alias named by what it is keeps that class, not the declared one;
//   4. arrays of numbers, strings and booleans come back as they were;
//   5. a None array (empty) and null elements come back as they were;
//   6. a single object still gets its class, and an object of a type with no
//      class comes back plain instead of throwing;
//   7. the same through a latent call (a Promise).
//
// SP3=<file> runs it against another copy; against sp3.js before the change
// only the two single objects of a known class pass: 15 checks fail.
'use strict';

const fs = require('fs');
const path = require('path');

const SP3 = process.env.SP3 ||
  path.join(__dirname, '..', 'skyrim-platform', 'src', 'platform_se', 'skyrim_platform', 'assets', 'sp3.js');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what); }
}
function attempt(what, fn) {
  try { return fn(); }
  catch (e) { fail++; console.log('FAIL  ' + what + ' threw: ' + e.message); return undefined; }
}

let index = 0;
function obj(type) {
  const o = { _skyrimPlatform_indexInPool: index++ };
  if (type !== undefined) o._sp3ObjectType = type;
  return o;
}

// The classes, as the VM lists them, and what each function gives back.
const BASES = {
  Form: '', Faction: 'Form', Quest: 'Form', Alias: '', ReferenceAlias: 'Alias',
  ObjectReference: 'Form', Actor: 'ObjectReference',
};
const RESULTS = {
  'Actor.getFactions': () => withType([obj('Faction'), obj('Faction')], 'Faction'),
  'Quest.getAliases': () => withType([obj('ReferenceAlias'), obj('MS01EltrysAliasScript'), null], 'Alias'),
  'Quest.getAliasByName': () => withType(obj('ReferenceAlias'), 'Alias'),
  'Quest.getIntegers': () => withType([1, 2, 3], ''),
  'Quest.getNames': () => withType(['a', 'b'], ''),
  'Quest.getFlags': () => withType([true, false], ''),
  'Quest.getNoneArray': () => withType([], 'Faction'),
  'Quest.getOwner': () => withType(obj('Actor'), 'Actor'),
  'Quest.getOdd': () => withType(obj('NotAClass'), 'NotAClass'),
  'Quest.getFactionsLater': () => {
    const p = Promise.resolve([obj('Faction')]);
    p._sp3ObjectType = 'Faction';
    return p;
  },
};
// As Sp3Api.cpp: the function's return type goes on an object result that
// has no type yet (an array or a Promise).
function withType(v, returnType) {
  if (v !== null && typeof v === 'object' && v._sp3ObjectType === undefined) {
    v._sp3ObjectType = returnType;
  }
  return v;
}

const api = {
  _sp3ListClasses: () => Object.keys(BASES),
  _sp3GetBaseClass: (c) => BASES[c] || '',
  _sp3ListStaticFunctions: () => [],
  _sp3ListMethods: (c) => Object.keys(RESULTS).filter(k => k.startsWith(c + '.')).map(k => k.slice(c.length + 1)),
  _sp3GetFunctionImplementation: (sp, c, m) => {
    const key = Object.keys(RESULTS).find(k => k.toLowerCase() === (c + '.' + m).toLowerCase());
    return function () { return RESULTS[key](); };
  },
  _sp3DynamicCast: () => true,
  _sp3RegisterWrapObjectFunction: () => {},
};

// sp3.js requires node:process for its aliases.
// The file is one arrow function expression with a closing semicolon, run by
// NapiHelper::RunScript as a script whose value is that function.
const src = fs.readFileSync(SP3, 'utf8').trim().replace(/;$/, '');
const factory = new Function('require', 'return (' + src + ');')(require);
const sp = factory(api, {});

async function main() {
  const quest = Object.create(sp.Quest.prototype);
  const actor = Object.create(sp.Actor.prototype);

  const factions = attempt('1 getFactions', () => actor.getFactions());
  if (factions) {
    yes('1 an array of objects is an array', Array.isArray(factions) && factions.length === 2);
    yes('1 each element is a Faction', Array.isArray(factions) && factions.every(f => f instanceof sp.Faction));
  }

  const aliases = attempt('2 getAliases', () => quest.getAliases());
  if (aliases) {
    yes('3 an alias named ReferenceAlias is a ReferenceAlias', aliases[0] instanceof sp.ReferenceAlias);
    yes('2 an element of a class the platform lacks gets the element type (Alias)',
        aliases[1] instanceof sp.Alias && !(aliases[1] instanceof sp.ReferenceAlias));
    yes('5 a null element stays null', aliases[2] === null);
  }

  const byName = attempt('3 getAliasByName', () => quest.getAliasByName());
  if (byName) {
    yes('3 a single alias keeps its own class', byName instanceof sp.ReferenceAlias);
  }

  const ints = attempt('4 getIntegers', () => quest.getIntegers());
  yes('4 numbers come back as numbers', JSON.stringify(ints) === '[1,2,3]');
  const names = attempt('4 getNames', () => quest.getNames());
  yes('4 strings come back as strings', JSON.stringify(names) === '["a","b"]');
  const flags = attempt('4 getFlags', () => quest.getFlags());
  yes('4 booleans come back as booleans', JSON.stringify(flags) === '[true,false]');

  const none = attempt('5 getNoneArray', () => quest.getNoneArray());
  yes('5 a None array comes back empty', Array.isArray(none) && none.length === 0);

  const owner = attempt('6 getOwner', () => quest.getOwner());
  yes('6 a single object still gets its class', owner instanceof sp.Actor);
  const odd = attempt('6 getOdd', () => quest.getOdd());
  yes('6 an object of a type with no class comes back plain',
      odd !== undefined && odd !== null && odd._skyrimPlatform_indexInPool !== undefined);

  let later;
  try { later = await quest.getFactionsLater(); }
  catch (e) { fail++; console.log('FAIL  7 getFactionsLater threw: ' + e.message); }
  if (later) {
    yes('7 a latent array of objects is an array of Factions',
        Array.isArray(later) && later.length === 1 && later[0] instanceof sp.Faction);
  }

  console.log(`\n${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
}

main();
