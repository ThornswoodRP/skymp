'use strict';
// ts/serverStop.ts (Thornswood #9056): a stop asked of the server writes
// every save before the process ends, and only a stop asked of this very
// process does. Also that ts/index.ts checks for it between ticks and stops
// ticking once it stops.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os'),Module=require('node:module');
const ts=require('typescript');
function load(file){
  const out=ts.transpileModule(fs.readFileSync(file,'utf8'),{compilerOptions:{module:ts.ModuleKind.CommonJS,target:ts.ScriptTarget.ES2022,esModuleInterop:true}}).outputText;
  const m=new Module(file);m.filename=file;m.paths=Module._nodeModulePaths(path.dirname(file));
  m._compile(out,file);return m.exports;
}
const root=path.join(__dirname,'..');
const stopMod=load(path.join(root,'ts/serverStop.ts'));

let failed=0;
function check(name,fn){try{fn();console.log('PASS  '+name);}catch(e){failed++;console.log('FAIL  '+name+': '+e.message);}}

const kPid=4242;
function setup(){
  const dir=fs.mkdtempSync(path.join(os.tmpdir(),'server-stop-'));
  const said={log:[],error:[],exit:[]};
  const hooks={log:(...a)=>said.log.push(a.join(' ')),error:(...a)=>said.error.push(a.join(' ')),exit:(c)=>said.exit.push(c)};
  const stopper=stopMod.ServerStop.inDataDir(dir,kPid,hooks);
  const file=path.join(dir,stopMod.kStopFileName);
  const server={calls:[],answer:{phase:'writes-completed',supportsDurableUpsert:true},throws:null,
    completeSavesForShutdown(t){this.calls.push(t);if(this.throws)throw new Error(this.throws);return this.answer;}};
  return {dir,said,stopper,file,server};
}

check('with no stop.json nothing is asked and nothing is said',()=>{
  const {stopper,said}=setup();
  assert.equal(stopper.askedByFile(),false);
  assert.deepEqual(said.error,[]);assert.equal(stopper.isStopping,false);
});

check('a stop.json naming this process asks it to stop',()=>{
  const {stopper,file}=setup();
  fs.writeFileSync(file,JSON.stringify({pid:kPid}));
  assert.equal(stopper.askedByFile(),true);
});

check('the stop writes every save, takes the file away and ends the process with 0',()=>{
  const {stopper,file,server,said}=setup();
  fs.writeFileSync(file,JSON.stringify({pid:kPid}));
  stopper.stop(server,'stop.json asked');
  assert.deepEqual(server.calls,[stopMod.kSaveTimeoutMs]);
  assert.equal(fs.existsSync(file),false,'stop.json is still there');
  assert.deepEqual(said.exit,[0]);
  assert.equal(stopper.isStopping,true);
  assert.ok(said.log.some(l=>/stopping \(stop\.json asked\): no more ticks, writing every save first/.test(l)),said.log.join('\n'));
  assert.ok(said.log.some(l=>/every save written in \d+ ms \(writes-completed, durable true\)/.test(l)),said.log.join('\n'));
});

check('saves that cannot all be written end the process with 1 and say why',()=>{
  const {stopper,server,said}=setup();
  server.throws='Terminal save completion exceeded its deadline';
  stopper.stop(server,'SIGTERM');
  assert.deepEqual(said.exit,[1]);
  assert.ok(said.error.some(l=>/could not all be written .*exceeded its deadline/.test(l)),said.error.join('\n'));
});

check('a second ask while stopping does not drain again',()=>{
  const {stopper,server,said}=setup();
  stopper.stop(server,'SIGINT');stopper.stop(server,'SIGTERM');
  assert.equal(server.calls.length,1);assert.deepEqual(said.exit,[0]);
});

check('a stop.json naming another process stops nothing, stays, and is said once',()=>{
  const {stopper,file,said}=setup();
  fs.writeFileSync(file,JSON.stringify({pid:kPid+1}));
  assert.equal(stopper.askedByFile(),false);assert.equal(stopper.askedByFile(),false);
  assert.equal(said.error.length,1,said.error.join('\n'));
  assert.match(said.error[0],/names process 4243, not this one \(4242\), so it stops nothing/);
  assert.equal(fs.existsSync(file),true);
});

check('a stop.json that is not JSON, or has no pid, stops nothing',()=>{
  const {stopper,file,said}=setup();
  fs.writeFileSync(file,'{"pid":');
  assert.equal(stopper.askedByFile(),false);
  assert.match(said.error[0],/is not JSON/);
  fs.writeFileSync(file,'{}');
  assert.equal(stopper.askedByFile(),false);
  assert.match(said.error[1],/names process undefined/);
  fs.writeFileSync(file,JSON.stringify({pid:String(kPid)}));
  assert.equal(stopper.askedByFile(),false,'a pid as text is not this process');
});

check('the drain is given at most the engine\'s own 30 second limit',()=>{
  assert.ok(Number.isInteger(stopMod.kSaveTimeoutMs)&&stopMod.kSaveTimeoutMs>=1&&stopMod.kSaveTimeoutMs<=30000);
});

check('index.ts checks for a stop between ticks and stops ticking once it stops',()=>{
  const src=fs.readFileSync(path.join(root,'ts/index.ts'),'utf8');
  assert.match(src,/ServerStop\.inDataDir\(settingsObject\.dataDir, pid,/);
  assert.match(src,/if \(stopper\.askedByFile\(\)\) \{\s*stopper\.stop\(server, "stop\.json asked"\);/);
  assert.match(src,/for \(const signal of \["SIGINT", "SIGTERM"\] as const\) \{\s*process\.on\(signal, \(\) => stopper\.stop\(server, signal\)\);/);
  assert.match(src,/while \(!stopper\.isStopping\) \{\s*const endTimerHistogram/);
  assert.doesNotMatch(src,/while \(1\)/,'a loop that keeps going after the stop');
});

if(failed){console.log(failed+' failed');process.exit(1);}
