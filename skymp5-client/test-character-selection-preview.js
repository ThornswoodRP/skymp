'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const types = { Race: 14, HeadPart: 12, TextureSet: 7, Armor: 26, Weapon: 41, Ammo: 42, WorldSpace: 71 };
let source = fs.readFileSync(path.join(__dirname,'src/services/services/characterSelectionPreview.ts'),'utf8');
source = require('node:module').stripTypeScriptTypes(
  fs.readFileSync(path.join(__dirname,'src/sync/tintPath.ts'),'utf8') + '\n' + source,{mode:'transform'});
source = source.replace(/^import .*?;\r?$/gm,'').replace(/^export /gm,'');
let roster, writes=[], stages=[], camera=[], clock=1000;
const realNow=Date.now; Date.now=()=>clock;
const { decodePreview, CharacterSelectionPreview } = new Function('fs','FormType','LoadGameService','applyAppearanceToPlayer','logError',source+'\nreturn {decodePreview,CharacterSelectionPreview};')(
  {readFileSync:()=>JSON.stringify(roster)}, types, function(){}, () => {}, () => {});
const payload = {race:'13746:Skyrim.esm',female:false,weight:50,skin:0x123456,hair:0xabcdef,head:['123:Light.esl'],texture:'',options:Array(19).fill(0),presets:Array(4).fill(0),tints:[],worn:[{form:'12:Skyrim.esm',count:1,worn:true,wornLeft:false}]};
const resolve=(desc,expected)=>desc.includes('Light')?0xfe000123:0x13746;
const data=decodePreview(JSON.stringify(payload),'Aldis',resolve);
assert.equal(data.appearance.headpartIds[0],0xfe000123);
assert.equal(data.equipment.inv.entries[0].count,1);
// Riekling records use a possessive folder name, even on unpainted faces.
const previewTint = texturePath => decodePreview(JSON.stringify({...payload,
  tints:[{type:13, argb:0x5678abcd, texturePath}]}),'Aldis',resolve).appearance.tints[0];
const paint = "Abba's Mods\\Actors\\Riekling\\character assets\\tintmasks\\rieklingforehead.dds";
assert.deepEqual(previewTint(paint), {type:13, argb:0x5678abcd, texturePath:paint});
for (const path of ["..\\bad.dds", "C:\\test.dds", "//server/share.dds", "/test.dds", "x.dds.js", "x\0.dds", "x".repeat(197)+".dds"]) {
  assert.throws(() => previewTint(path), /preview tint/);
}
assert.throws(()=>decodePreview(JSON.stringify({...payload,options:[0]}),'Aldis',resolve));
assert.throws(()=>decodePreview(JSON.stringify({...payload,worn:[{form:'x',count:0,worn:true,wornLeft:false}]}),'Aldis',resolve));
let connected=false, events={}, emitted={};
const formTypes={0x13746:types.Race,0xfe000123:types.HeadPart,0x12:types.Armor,0x1001408:types.WorldSpace};
const player={is3DLoaded:()=>true,getWorldSpace:()=>({getFormID:()=>0x1001408}),setAlpha:()=>{}};
const sp={mpClientPlugin:{isConnected:()=>connected}, Game:{getModCount:()=>2,getModName:i=>['Skyrim.esm','Dawnguard.esm'][i],getLightModCount:()=>1,getLightModName:()=> 'Light.esl',getPlayer:()=>player,getFormEx:id=>({getType:()=>formTypes[id]})}, getPreviewFormType:id=>formTypes[id],Ui:{isMenuOpen:()=>false},setCharacterPortraitCamera:y=>{camera.push(y);return y===null?'closed':'live';}, browser:{executeJavaScript:s=>writes.push(s)}};
const ctl={on:(event,fn)=>events[event]=fn,emitter:{on:(event,fn)=>emitted[event]=fn},lookupListener:()=>({loadGame:(...args)=>stages.push(args)})};
const preview=new CharacterSelectionPreview(sp,ctl);
roster={characters:[{profileId:1,name:'Aldis',preview:JSON.stringify(payload)},{profileId:2,name:'Sera',preview:JSON.stringify(payload)},{profileId:3,banned:true,preview:JSON.stringify(payload)}]};
global.__thornswoodChoiceHeld=true;
preview.select(1);events.tick();assert.equal(stages.length,1);assert.equal(stages[0][6].entries[0].baseId,0x12);assert(global.__thornswoodSelectionBusy);
let completed=false;preview.stop(()=>{completed=true;});assert(!completed);
emitted.gameLoad({isCausedBySkyrimPlatform:true});events.update();assert(completed);assert.equal(camera.at(-1),null);assert(!global.__thornswoodSelectionBusy);assert(global.__thornswoodSelectionStage);
preview.select(2);events.tick();assert.equal(stages.length,2);emitted.gameLoad({isCausedBySkyrimPlatform:true});events.update();clock+=600;events.update();assert(writes.some(x=>x.includes('2,"ready"')));
preview.select(3);events.update();events.tick();assert.equal(stages.length,2);assert(writes.some(x=>x.includes('3,"unavailable"')));
connected=true;preview.select(1);events.tick();assert.equal(stages.length,2);
Date.now=realNow;
console.log('PASS appearance descriptors, basic worn inventory, locked slots, stage load drain, real camera status, and connection fence');
