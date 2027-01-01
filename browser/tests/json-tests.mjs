import fs from 'node:fs';
import assert from 'node:assert/strict';
const module=new WebAssembly.Module(fs.readFileSync(new URL('../dist/bzvm.wasm',import.meta.url)));
let instance, pending=false, readCount=0;
const output=[], timers=[];
const decode=p=>{const m=new Uint8Array(instance.exports.memory.buffer);let end=p;while(m[end])end++;return new TextDecoder().decode(m.subarray(p,end));};
const files=new Map([['person.json','{"name":"Ada","age":36,"enabled":true,"phone-number":"123"}']]);
const wasi={};for(const imp of WebAssembly.Module.imports(module))if(imp.module==='wasi_snapshot_preview1')wasi[imp.name]=()=>0;
instance=new WebAssembly.Instance(module,{wasi_snapshot_preview1:wasi,bzvm:{
 javascript:()=>0,
 now:()=>performance.now(),wall_time:()=>Date.now(),input_session:()=>{},network:()=>0,
 local_time:()=>0,convert_local_time:()=>NaN,write:()=>1,raw:()=>1,bind:()=>1,
 print:p=>output.push(decode(p)),schedule:(id,ms)=>{timers.push(id);return 1;},
 read:(p,out,capacity)=>{
  readCount++;
  if(pending){pending=false;return -2;}
  const request=decode(p),exists=request.startsWith('File.exists:');
  const path=request.replace(/^(JSON.file:|File.exists:)/,'');
  const source=exists ? (files.has(path)?'alive':'dead') : files.get(path);if(source===undefined)return -1;
  const bytes=Buffer.from(source+'\0');if(bytes.length>capacity)return -1;
  new Uint8Array(instance.exports.memory.buffer).set(bytes,out);return bytes.length-1;
 }
}});
instance.exports._initialize?.();
function call(name,...args){const pointers=args.map(s=>{const b=Buffer.from(s+'\0'),p=instance.exports.malloc(b.length);new Uint8Array(instance.exports.memory.buffer).set(b,p);return p;});try{return instance.exports[name](...pointers);}finally{pointers.forEach(p=>instance.exports.free(p));}}
const schema='noticed JSON PersonSchema[] (name: text: age: number: enabled: status: phone-number: text:)';
function run(body,{global='',imports='import ZSharp.JSON():',error,delay=false,activeSchema=schema}={}){
 instance.exports.bzvm_reset();output.length=timers.length=0;
 assert.equal(call('bzvm_load',`zsharp=type.script noticed room Main[] (${imports} ${activeSchema} ${global} noticed brain Start[] (${body}))`,'Main'),1,decode(instance.exports.bzvm_error()));
 pending=delay;let result=instance.exports.bzvm_run();
 while(result && timers.length)result=instance.exports.bzvm_resume(timers.shift());
 if(error){assert.equal(result,0);assert.match(decode(instance.exports.bzvm_error()),error);}else assert.equal(result,1,decode(instance.exports.bzvm_error()));
}
run('text Path="person.json": JSON Person=JSON.load(PersonSchema,Path): Print(Person.name): Print(Person.age): Print(Person.enabled): Print(Person["phone-number"]):', {delay:true});
assert.deepEqual(output,['Ada','36','alive','123']);
run('Print(Person.name): Print(Main.Person.age): number.set:Person.age=40: Print(Person.age):', {global:'noticed JSON Person=JSON.load(PersonSchema,"person.json"):'});
assert.deepEqual(output,['Ada','36','40']);
files.set('precise.json','{"name":"Ada","age":900719925474099312345,"enabled":true,"phone-number":"123"}');
run('JSON Person=JSON.load(PersonSchema,"precise.json"): Print(Person.age):');
assert.deepEqual(output,['900719925474099312345']);
run('Print(File.exists("person.json")): Print(File.exists("missing.json")): text Path="notes.txt": Print(File.read(Path)):',{imports:'',delay:true,error:/could not read project file/});
assert.deepEqual(output,['alive','dead']);
files.set('notes.txt','Hello from a public project file!');
run('Print(File.read("notes.txt")):',{imports:'',delay:true});
assert.deepEqual(output,['Hello from a public project file!']);
run('JSON Person=JSON.load(PersonSchema,"person.json"): Print(Person.name):',{imports:'',error:/requires import/});
for(const source of ['{}','[]','{"name":1,"age":36,"enabled":true,"phone-number":"123"}',
 '{"name":"Ada","age":36,"enabled":"true","phone-number":"123"}',
 '{"name":"Ada","age":36,"enabled":true,"phone-number":"123","extra":0}',
 '{"name":"Ada","age":36,"enabled":true,"phone-number":"123"} trailing']) {
 files.set('bad.json',source);run('JSON Person=JSON.load(PersonSchema,"bad.json"):',{error:/does not match schema/});
}
run('JSON Person=JSON.load(PersonSchema,"missing.json"):',{error:/could not read JSON/});
for(const path of ['../private.json','/private.json','https://example.com/file','%2e%2e/private.json','Data//file.json'])
 run(`JSON Person=JSON.load(PersonSchema,"${path}"):`,{error:/safe project-relative path/});
run('JSON Person=JSON.load(PersonSchema,"person.json"): Print(Person.missing):',{error:/no field/});
run('JSON Person=JSON.load(PersonSchema,"person.json"): number.set:Person.age="bad":',{error:/declared type/});

const nestedSchema=`noticed JSON ServerSchema[] (
 src_record: [
  host: text:
  port: number:
  item: text():
  samples: number():
  details: [ eula-blocked: status: ]:
 ]:
 port: number:
)`;
const serverJson='{"src_record":{"details":{"eula-blocked":false},"samples":[3,900719925474099312345],"item":["1d","2d","3d","4d"],"port":25565,"h\\u006fst":"localhost"},"port":900719925474099398765}';
const serverLocal='JSON Server=JSON.load(ServerSchema,"server.json"):';
files.set('server.json',serverJson);
run(`${serverLocal}
 Print(Server.src_record.host):
 Print(Server["src_record"].details["eula-blocked"]):
 Print(Server["src_record"]["samples"][1]):
 Print(Server.src_record.item[3]):
 Print(Server.src_record.item.Length):
 Print(Server.port):
 number.set:Server.src_record.port=25566:
 Print(Server.src_record.port):
`,{activeSchema:nestedSchema,delay:true});
assert.deepEqual(output,['localhost','dead','900719925474099312345','4d','4','900719925474099398765','25566']);
run('Print(Main.Server.src_record.host): Print(Main.Server.src_record.samples[0]):',{
 activeSchema:nestedSchema,global:'noticed JSON Server=JSON.load(ServerSchema,"server.json"):'
});
assert.deepEqual(output,['localhost','3']);
files.set('server.json',serverJson.replace('["1d","2d","3d","4d"]','[]'));
run(`${serverLocal} Print(Server.src_record.item.Length):`,{activeSchema:nestedSchema});
assert.deepEqual(output,['0']);
for(const invalid of [
 serverJson.replace('"item":["1d","2d","3d","4d"],',''),
 serverJson.replace('"details":{"eula-blocked":false}','"details":[]'),
 serverJson.replace('"details":{"eula-blocked":false}','"details":{"eula-blocked":false,"extra":0}'),
 serverJson.replace('"details":{"eula-blocked":false}','"details":{"eula-blocked":false,"eula-blocked":true}'),
 serverJson.replace('["1d","2d","3d","4d"]','["1d",2]'),
 serverJson.replace('[3,900719925474099312345]','[3,"4"]'),
 serverJson+'\0{}'
]){
 files.set('server.json',invalid);
 run(serverLocal,{activeSchema:nestedSchema,error:/does not match schema/});
}
files.set('server.json',serverJson);
run(`${serverLocal} number.set:Server.src_record.port="bad":`,{activeSchema:nestedSchema,error:/declared type/});
run(`${serverLocal} Server.src_record=Server.src_record:`,{activeSchema:nestedSchema,error:/individual fields/});

readCount=0;
run(`text Raw=${JSON.stringify(serverJson)}:
 JSON Server=JSON.parse(ServerSchema,Raw):
 Print(Server.src_record.host):
 Print(Server.src_record.samples[1]):
 Print(JSON.parse(ServerSchema,Raw).src_record.item.Length):
`,{activeSchema:nestedSchema});
assert.deepEqual(output,['localhost','900719925474099312345','4']);
assert.equal(readCount,0);
run('JSON Server=JSON.parse(ServerSchema,"{}"):',{activeSchema:nestedSchema,error:/does not match schema/});
run('JSON Server=JSON.parse(ServerSchema,123):',{activeSchema:nestedSchema,error:/requires JSON text/});

const playersSchema='noticed JSON Status[] (players: [ online: number: max: number: ]:)';
const onlinePlayers='noticed text OnlinePlayers = JSON.load(Status, ServerData).players.online + "/" + JSON.load(Status, ServerData).players.max:';
const playersJson='{"players":{"online":12,"max":40}}';
files.set('players.json',playersJson);
readCount=0;
run('Print(OnlinePlayers):',{
 activeSchema:playersSchema,global:`noticed text ServerData=${JSON.stringify(playersJson)}: ${onlinePlayers}`
});
assert.deepEqual(output,['12/40']);
assert.equal(readCount,0);
run('Print(Main.OnlinePlayers):',{
 activeSchema:playersSchema,global:`noticed text ServerData="players.json": ${onlinePlayers}`,delay:true
});
assert.deepEqual(output,['12/40']);

instance.exports.bzvm_reset();
assert.equal(call('bzvm_load',`zsharp=type.script noticed room Main[] (import ZSharp.JSON(): ${schema} noticed JSON Person=JSON.load(PersonSchema,"person.json"): noticed brain Start[] (Print(Person.name):))`,'Main'),1);
assert.equal(decode(instance.exports.bzvm_json_path(0,0)),'person.json');
assert.equal(decode(instance.exports.bzvm_json_path(0,1)),'');
console.log('PASS: browser JSON schemas, nested objects, typed arrays, exact numbers, raw text, and room initializers');
