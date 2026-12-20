const assert=require('node:assert/strict');
const fs=require('node:fs');
const {stripTypeScriptTypes}=require('node:module');
const code=fs.readFileSync(__dirname+'/src/services/mechanics/detachedObservationRenderer.ts','utf8')
  .replace(/^import.*;\r?$/gm,'').replace(/^declare module "skyrimPlatform" \{[\s\S]*?^\}/m,'').replace(/^export /gm,'');
const FormType={Cell:60,WorldSpace:71,NPC:43,Armor:26,Weapon:41,Ammo:42};
const LoadGameService={},RemoteServer={},NetworkingService={},TimeService={},WorldCleanerService={},WorldView={};
const calls=[],forms=new Map();let currentWorld=17,focused=true,nextId=0xff000010;
const marker=()=>({getType:()=>FormType.WorldSpace,getFormID:()=>currentWorld});
const player={getWorldSpace:marker,getParentCell:marker,is3DLoaded:()=>true,setAlpha:(...a)=>calls.push(['alpha',...a]),setGhost:v=>calls.push(['ghost',v]),placeAtMe:()=>{
  const id=nextId++;const actor={getFormID:()=>id,is3DLoaded:()=>true,enableAI:v=>calls.push(['AI',v]),setRestrained:v=>calls.push(['restrain',v]),setGhost:v=>calls.push(['cloneGhost',v]),blockActivation:v=>calls.push(['activate',v]),enableNoWait:()=>{},disableNoWait:()=>{},delete:()=>{forms.delete(id);calls.push(['delete',id]);}};
  forms.set(id,actor);return actor;
}};
forms.set(17,{getType:()=>FormType.WorldSpace});forms.set(18,{getType:()=>FormType.Cell});forms.set(30,{getType:()=>FormType.NPC});
const storage={};const sp={storage,Game:{getPlayer:()=>player,getFormEx:id=>forms.get(id)||null,getModCount:()=>1,getModName:()=>"Skyrim.esm",getLightModCount:()=>0,quitToMainMenu:()=>calls.push(['quit'])},Actor:{from:v=>v},Cell:{from:v=>v},WorldSpace:{from:v=>v},Ui:{isMenuOpen:()=>false},browser:{isFocused:()=>focused},TESModPlatform:{clearTintMasks:()=>{},pushTintMask:()=>{},moveRefrToPosition:(a,...rest)=>calls.push(['move',a.getFormID(),...rest.slice(2)])},setObservationStageControls:v=>{calls.push(['controls',v]);return true},observeLoadedActor:(...a)=>{calls.push(['camera',...a]);return true;}};
const instances=new Map([[LoadGameService,{loadGame:(...a)=>calls.push(['load',...a])}],[RemoteServer,{suspendForDetachedObservation:()=>calls.push(['suspend'])}],[TimeService,{getTime:()=>({newGameHourValue:12})}],[NetworkingService,{close:()=>calls.push(['disconnect'])}],[WorldCleanerService,{modWcProtection:(...a)=>calls.push(['protect',...a])}],[WorldView,{destroy:()=>calls.push(['destroy']),waitGameTimeAndAllowFormViewUpdate:()=>{}}]]);
const controller={lookupListener:k=>instances.get(k)};
const globals=globalThis;
const Renderer=new Function('FormType','LoadGameService','RemoteServer','NetworkingService','TimeService','WorldCleanerService','WorldView','applyAppearance','applyEquipment','applyAnimation','dispatchBrowserEvent','sendCustomPacket','logError',stripTypeScriptTypes(code,{mode:"transform"})+'\nreturn DetachedObservationRenderer;')(FormType,LoadGameService,RemoteServer,NetworkingService,TimeService,WorldCleanerService,WorldView,()=>forms.get(30),()=>{},()=>{},(_sp,name)=>calls.push(['event',name]),(_c,type,data)=>calls.push(['packet',type,data]),()=>{});
const target=0xff000001,frame={session:'1',sequence:1,target,world:17,actors:[{id:target,baseId:30,pos:[1,2,3],rot:[0,0,90],dead:false}]};
let r=new Renderer(sp,controller);
assert.equal(r.begin(target,'1'),true);assert.equal(globals.__thornswoodObservationStage,'preparing');assert.equal(storage.thornswoodObservationActive,true);
r.render(frame);r.update();assert.equal(globals.__thornswoodObservationStage,'loading');
const load=calls.find(c=>c[0]==='load');assert.deepEqual(load.slice(1,4),[[1,2,3],[0,0,90],17]);assert.deepEqual(load[7],{entries:[]});assert.equal(calls.filter(c=>c[0]==='move').length,0);
r.onLoad(true);r.update();const move=calls.find(c=>c[0]==='move');assert.ok(move[1]>=0xff000010);assert.deepEqual(move.slice(2,5),[1,2,3]);assert.ok(!calls.some(c=>c[0]==='move'&&c[1]===0x14));assert.ok(calls.some(c=>c[0]==='camera'&&c[1]===move[1]));
assert.equal(r.render({...frame,world:18}),false);r.end();r.update();assert.equal(globals.__thornswoodObservationStage,'waiting');assert.ok(calls.some(c=>c[0]==='delete'&&c[1]===move[1]));
r.restoreBarrier('other');assert.equal(globals.__thornswoodObservationStage,'waiting');r.restoreBarrier('1');assert.equal(globals.__thornswoodObservationStage,'restoring');r.restored('1');assert.equal(storage.thornswoodObservationActive,true);globals.__thornswoodObservationOwnerReady=true;r.update();assert.ok(calls.some(c=>c[0]==='packet'&&c[1]==='thornswoodObservationRestoreReady'&&c[2].session==='1'));r.restored('1');assert.equal(storage.thornswoodObservationActive,false);assert.equal(globals.__thornswoodObservationStage,undefined);
r=new Renderer(sp,controller);assert.equal(r.begin(target,'2'),true);r.render({...frame,session:'2'});r.update();r.connectionLost();r.update();assert.equal(globals.__thornswoodObservationStage,'loading');r.onLoad(true);r.update();assert.equal(globals.__thornswoodObservationStage,'failed');assert.ok(calls.find(c=>c[0]==='quit'));r.mainMenuOpened();assert.equal(globals.__thornswoodObservationStage,undefined);
console.log('PASS detached scene loads exact requested world and empty local pack, clones never move the owner, exact close/restore receipts, world-change close, disconnect during load stays fenced through title');

