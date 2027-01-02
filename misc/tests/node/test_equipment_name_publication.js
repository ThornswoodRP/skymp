'use strict';
// Execute the real receiver and FormView equipment branch. Name-only packets
// refresh the cached record without running the destructive re-equip path.
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict');
const ts=require('../../../skymp5-client/node_modules/typescript');
const root=path.join(__dirname,'../../../skymp5-client/src');
const source=fs.readFileSync(path.join(root,'services/services/remoteServer.ts'),'utf8');
const js=ts.transpileModule(source,{compilerOptions:{module:ts.ModuleKind.CommonJS,target:ts.ScriptTarget.ES2018}}).outputText;
const storage={};
const sandbox={exports:{},require(name){
  if(name==='skyrimPlatform')return{on(){},storage,Game:{}};
  if(name.endsWith('/clientListener'))return{ClientListener:class{}};
  if(name.endsWith('/logging'))return{logError(){throw Error('unexpected missing model');}};
  return{};
}};
vm.runInNewContext(js,sandbox);
const old={inv:{entries:[{baseId:0x12eb7,count:1,name:'Keepsake (25%)',worn:true}]},numChanges:8};
const repaired=structuredClone(old);repaired.inv.entries[0].name='Keepsake';
const service=Object.create(sandbox.exports.RemoteServer.prototype);
storage.worldModel={forms:[{equipment:old}]};service.getIdManager=()=>({getId:()=>0});
service.onUpdateEquipmentMessage({message:{idx:123,data:repaired}});
assert.equal(service.worldModel.forms[0].equipment,repaired,'the real receiver updates names even at the same counter');
const viewSource=fs.readFileSync(path.join(root,'view/formView.ts'),'utf8');
// Find the branch itself, independent of the next call in applyAll.
const file=ts.createSourceFile('formView.ts',viewSource,ts.ScriptTarget.Latest,true);
const formView=file.statements.find(s=>ts.isClassDeclaration(s)&&s.name?.text==='FormView');
const method=formView.members.find(m=>ts.isMethodDeclaration(m)&&m.name.getText()==='applyAll');
const equipment=method.body.statements.find(s=>ts.isIfStatement(s)&&s.expression.getText()==='model.equipment');
assert(equipment,'applyAll handles equipment');
const apply=new Function('model','actor','isBadMenuShown','Date','applyEquipment',equipment.getText());
const view={eqState:{lastNumChanges:8,lastEqMoment:0},spawnMoment:1};
let replacements=0;
const run=(model,actor={})=>apply.call(view,model,actor,()=>false,{now:()=>10000},target=>{
  assert.equal(target,actor,'equipment goes on the actor checked by the view');
  replacements++;return true;
});
run(service.worldModel.forms[0]);
assert.equal(replacements,0,'same-counter names do not invoke removeAllItems/unequipAll equipment application');
const next=structuredClone(repaired);next.numChanges=9;
service.onUpdateEquipmentMessage({message:{idx:123,data:next}});
run(service.worldModel.forms[0],null);
assert.equal(replacements,0,'no actor leaves the new equipment pending');
run(service.worldModel.forms[0]);
assert.equal(replacements,1,'a real equipment change still enters the normal branch');
console.log('PASS real receiver/model: names refresh at the same counter without re-equipping');
