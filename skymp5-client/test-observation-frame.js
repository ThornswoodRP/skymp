'use strict';
const assert=require('node:assert/strict'), fs=require('node:fs'), path=require('node:path');
const source=['src/sync/tintPath.ts','src/services/mechanics/observationFrame.ts']
  .map(file=>fs.readFileSync(path.join(__dirname,file),'utf8').replace(/^export /gm,'').replace(/^import .*;$/gm,'')).join('\n');
const {ObservationFrames,decodeObservationFrame}=new Function(require('node:module').stripTypeScriptTypes(source)+'\nreturn {ObservationFrames,decodeObservationFrame};')();
const pose={id:101,baseId:0,pos:[1,2,3],rot:[0,0,90],dead:false,inventory:'private'};
const raw={customPacketType:'thornswoodObservationFrame',session:'1',sequence:1,world:60,target:101,actors:[pose],ownerHealth:'private'};
assert.equal(decodeObservationFrame(JSON.stringify(raw)).actors[0].inventory,undefined);
assert.equal(decodeObservationFrame(JSON.stringify(raw)).ownerHealth,undefined);
const observedTint = texturePath => {
  const appearance = {isFemale:true,raceId:42,weight:50,skinColor:0x654321,hairColor:0x111111,
    headpartIds:[],headTextureSetId:0,options:Array(19).fill(0),presets:[0,0,0,0],
    tints:[{texturePath,argb:-1,type:13}]};
  return decodeObservationFrame(JSON.stringify({...raw,actors:[{...pose,appearance}]})).actors[0].appearance;
};
const paint = "Abba's Mods\\Actors\\Riekling\\character assets\\tintmasks\\rieklingforehead.dds";
assert.deepEqual(observedTint(paint)?.tints,[{texturePath:paint,argb:-1,type:13}]);
for (const path of ["..\\bad.dds", "C:\\test.dds", "\\\\server\\share.dds", "/test.dds", "x.dds.js", "x\0.dds", "x".repeat(197)+".dds"]) {
  assert.equal(observedTint(path), undefined);
}
assert.equal(decodeObservationFrame(JSON.stringify({...raw,actors:[pose,pose]})),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,actors:[{...pose,pos:[NaN,2,3]}]})),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,actors:[{...pose,dead:true}]})),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,target:102})),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,world:0})),undefined);
const session=new ObservationFrames();
assert.equal(session.accept(JSON.stringify(raw),0),false);
assert.equal(session.arm('1',101,0),true);
assert.equal(session.accept(JSON.stringify(raw),1),true);
const frame=session.read(1);frame.actors[0].pos[0]=999;
assert.equal(session.read(2).actors[0].pos[0],1);
assert.equal(session.accept(JSON.stringify({...raw,target:102,actors:[{...pose,id:102}]}),2),false);
assert.equal(session.read(3002),undefined);
assert.equal(session.accept(JSON.stringify(raw),3003),false);
assert.equal(session.arm('1',101,3003),true);
assert.equal(session.accept(JSON.stringify(raw),3004),true);
session.clear();assert.equal(session.read(3004),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,session:'01'})),undefined);
assert.equal(decodeObservationFrame(JSON.stringify({...raw,sequence:0})),undefined);
assert.equal(session.arm('2',101,4000),true);
assert.equal(session.accept(JSON.stringify(raw),4001),false);
assert.equal(session.accept(JSON.stringify({...raw,session:'2',sequence:2}),4001),true);
assert.equal(session.accept(JSON.stringify({...raw,session:'2',sequence:1}),4002),false);
console.log('PASS bounded observer frame, no private keys, target and lease isolation');
