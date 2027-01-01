import fs from 'node:fs';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';

const module = new WebAssembly.Module(fs.readFileSync(process.env.ZSHARP_BZVM_WASM ||
  new URL('../dist/bzvm.wasm', import.meta.url)));
let instance;
const writes = [], timers = [], bindings = new Map(), printed = [];
const decode = pointer => {
  const bytes = new Uint8Array(instance.exports.memory.buffer);
  let end = pointer; while (bytes[end]) end++;
  return new TextDecoder().decode(bytes.subarray(pointer, end));
};
const put = text => {
  const bytes = Buffer.from(text + '\0'), pointer = instance.exports.malloc(bytes.length);
  new Uint8Array(instance.exports.memory.buffer).set(bytes, pointer); return pointer;
};
const wasi = {};
for (const item of WebAssembly.Module.imports(module)) {
  if (item.module === 'wasi_snapshot_preview1') wasi[item.name] = () => 0;
}
instance = new WebAssembly.Instance(module, {bzvm: {
  now: () => performance.now(),
  input_session: () => {},
  network: () => 0,
  javascript: () => 0,
  wall_time: () => Date.now(),
  local_time: (ms, field) => {const d=new Date(ms);return [d.getFullYear(),d.getMonth()+1,d.getDate(),d.getHours(),d.getMinutes(),d.getSeconds(),d.getDay()][field];},
  convert_local_time: () => NaN,
  read: (path, output) => {
    assert.equal(decode(path), 'Browser.input.value');
    const bytes = Buffer.from('test\0');
    new Uint8Array(instance.exports.memory.buffer).set(bytes, output); return bytes.length - 1;
  },
  write: (path, value) => { writes.push([decode(path), decode(value)]); return 1; },
  bind: (id, target) => { bindings.set(decode(id), decode(target)); return 1; },
  schedule: (id, delay) => { timers.push({id, delay}); return 1; },
  raw: () => 1, print: pointer => printed.push(decode(pointer))
}, wasi_snapshot_preview1: wasi});
instance.exports._initialize?.();
const invoke = (method, ...args) => {
  const pointers = args.map(put);
  try { assert.equal(instance.exports[method](...pointers), 1, decode(instance.exports.bzvm_error())); }
  finally { pointers.forEach(pointer => instance.exports.free(pointer)); }
};
const settingsText = `zsharp = type.settings
Project: "Browser Test":
PID: "browser_test":
Version: [1.0.0.0]:
Authors: ["Tester"]:
Description: "Local website":
ZSharp: [1.2.2.0]:
Dependencies ():
`;
invoke('bzvm_settings', settingsText);
assert.equal(decode(instance.exports.bzvm_project_id()), 'browser_test');
assert.equal(decode(instance.exports.bzvm_project_name()), 'Browser Test');
if (process.env.ZSHARP_EXPECT_GEN2 === '1') {
  invoke('bzvm_settings', settingsText.replace('[1.2.2.0]', '[2.0.0.0]'));
  invoke('bzvm_settings', settingsText);
}
for (const [source, expected] of [
  [settingsText.replace('PID: "browser_test":', ''), 'must define'],
  [settingsText.replace('Dependencies ():', 'Dependencies ( playfab:1.0.0.0: ):'), 'Store dependencies'],
  [settingsText.replace('[1.2.2.0]', process.env.ZSHARP_EXPECT_GEN2 === '0' ?
    '[1.99.0.0]' : '[2.99.0.0]'), 'newer bZVM']
]) {
  const pointer=put(source);
  try {assert.equal(instance.exports.bzvm_settings(pointer),0);assert.ok(decode(instance.exports.bzvm_error()).includes(expected));}
  finally {instance.exports.free(pointer);}
}
const resume = () => {
  const timer = timers.shift(); assert.ok(timer);
  assert.equal(instance.exports.bzvm_resume(timer.id), 1, decode(instance.exports.bzvm_error()));
  return timer;
};
const commentSource = `/* before the header */
zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  /* A multiline comment can contain a second opener /*
  Print("commented out"):
  */
  Print(8 / /* divisor */ 2):
  Print("/* text */ // still text"):
  // Print("still commented out"):
 )
)
/**/`;
invoke('bzvm_start', commentSource, 'Comments');
assert.deepEqual(printed, ['4', '/* text */ // still text']);
printed.length = 0;
const commentPointers = [put(commentSource + '\n  /* unclosed\ncomment'), put('Comments')];
try {
  assert.equal(instance.exports.bzvm_start(...commentPointers), 0);
  assert.equal(decode(instance.exports.bzvm_error()), 'Comments:14:3: unterminated block comment');
} finally {
  commentPointers.forEach(pointer => instance.exports.free(pointer));
}
invoke('bzvm_start', `zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  if[Browser.input.value != ""] (
   Browser.output.content.set: "A " + Browser.input.value + " " + 10 + " " + alive:
  ) else ( Browser.output.content.set: "wrong": )
  Browser.button.clicked: (
   text Message = "after":
   wait(5s):
   Browser.output.content.set: Message + " click":
  ):
  Browser.output.content.set: "registered":
  Function.call(Main:Main:Child):
  Browser.output.content.set: "parent resumed":
 )
 noticed brain Child[] (
  text Message = "child":
  wait(5ms):
  Browser.output.content.set: Message:
  wait(0ms):
  Browser.output.content.set: "child done":
 )
)`, 'Main');
assert.deepEqual(writes.map(item => item[1]), ['A test 10 alive', 'registered']);
assert.equal(timers[0].delay, 5);
assert.equal(bindings.size, 1);
// A separate click can run while startup is waiting; locals belong to each task.
invoke('bzvm_call', bindings.get('button'));
assert.equal(timers[1].delay, 5000);
assert.equal(resume().delay, 5);
assert.equal(writes.at(-1)[1], 'child');
assert.equal(resume().delay, 5000);
assert.equal(writes.at(-1)[1], 'after click');
assert.equal(resume().delay, 0);
assert.deepEqual(writes.slice(-2).map(item => item[1]), ['child done', 'parent resumed']);
// Cancellation invalidates suspended continuations.
invoke('bzvm_call', bindings.get('button'));
const cancelled = timers.shift(); instance.exports.bzvm_cancel();
assert.equal(instance.exports.bzvm_resume(cancelled.id), 0);
// Both branches, else-if, multiple mixed fields, and repeated loop waits.
writes.length = 0;
invoke('bzvm_start', `zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  if[1 == 2] ( Browser.output.content.set: "wrong": )
  else if[2 == 2] ( Browser.output.content.set: "else if": )
  else ( Browser.output.content.set: "wrong": )
  if[alive == dead] ( Print("wrong"): ) else ( Browser.output.content.set: "else": )
  number Count = 0:
  loop (
   Browser.output.content.set: "count " + Count:
   wait(1ms):
   number.set:Count = Count + 1:
  )
 )
)`, 'Main');
assert.deepEqual(writes.map(item => item[1]), ['else if', 'else', 'count 0']);
resume(); assert.equal(writes.at(-1)[1], 'count 1');
resume(); assert.equal(writes.at(-1)[1], 'count 2');
instance.exports.bzvm_cancel(); timers.length = 0;
// Invalid delays, tight loops, and invalid Math domains fail without scheduling timers.
for (const [body, expected] of [
  ['wait(2147483648ms):', 'browser wait must be between'],
  ['loop ( Print("busy"): )', 'browser instruction budget exceeded'],
  ['Print(Math.asin(1.01)):', 'Math.asin requires a number between -1 and 1'],
  ['Print(Math.acos(-1.01)):', 'Math.acos requires a number between -1 and 1']
]) {
  const sourcePointer=put(`zsharp = type.script noticed room Main[] ( noticed brain Start[] ( ${body} ) )`);
  const namePointer=put('Main');
  try {
    assert.equal(instance.exports.bzvm_start(sourcePointer,namePointer),0);
    assert.ok(decode(instance.exports.bzvm_error()).includes(expected));
    assert.equal(timers.length,0);
  } finally {instance.exports.free(sourcePointer);instance.exports.free(namePointer);}
}
console.log('PASS: if/else-if/else, mixed text fields, inline clicks, nested waits, concurrent tasks, loop continuations and cancellation');
// Imported scripts retain separate rooms/callback identities, including after waits.
instance.exports.bzvm_reset();writes.length=0;bindings.clear();
const load = (source,name) => {
  const s=put(source),n=put(name);
  try {const result=instance.exports.bzvm_load(s,n);assert.ok(result>0,decode(instance.exports.bzvm_error()));return result;}
  finally {instance.exports.free(s);instance.exports.free(n);}
};
load(`zsharp = type.script noticed room Main[] (
 import browser_test.Messages():
 noticed brain Start[] (
  Function.call(Messages:Messages:Show):
  Browser.output.content.set: "main after foreign wait":
  Browser.button.clicked: Function.call(Messages:Messages:Show):
 )
)`,'Main');
load(`zsharp = type.script noticed room Messages[] (
 import browser_test.Main():
 noticed brain Start[] ( Browser.output.content.set: "must not auto-run": )
 noticed brain Show[] (
  text Message = "from Messages":
  wait(2ms):
  Browser.output.content.set: Message:
 )
)`,'Messages');
assert.equal(instance.exports.bzvm_import_count(0),1);
assert.equal(decode(instance.exports.bzvm_import(0,0)),'browser_test.Messages');
assert.equal(instance.exports.bzvm_run(),1,decode(instance.exports.bzvm_error()));
assert.equal(writes.length,0);resume();
assert.deepEqual(writes.map(item=>item[1]),['from Messages','main after foreign wait']);
invoke('bzvm_call',bindings.get('button'));resume();
assert.equal(writes.at(-1)[1],'from Messages');
// A loaded file is not automatically authorized in every calling room.
instance.exports.bzvm_reset();
load('zsharp = type.script noticed room Main[] ( noticed brain Start[] ( Function.call(Messages:Messages:Show): ) )','Main');
load('zsharp = type.script noticed room Messages[] ( noticed brain Show[] () )','Messages');
assert.equal(instance.exports.bzvm_run(),0);
assert.ok(decode(instance.exports.bzvm_error()).includes('requires an import'));
// Duplicate filenames cannot silently resolve to an arbitrary script.
const duplicate=put('zsharp = type.script noticed room Main[] ()'),duplicateName=put('Messages');
assert.equal(instance.exports.bzvm_load(duplicate,duplicateName),0);
assert.ok(decode(instance.exports.bzvm_error()).includes('duplicate script filenames'));
instance.exports.free(duplicate);instance.exports.free(duplicateName);
console.log('PASS: multi-file imports, cross-file functions/clicks, nested cross-file waits, entry-only startup, import authorization and duplicate detection');
printed.length=0;
invoke('bzvm_start',fs.readFileSync(new URL('./fixtures/Core.zsharp',import.meta.url),'utf8'),'Core');
assert.deepEqual(printed,['30','Hello, Alex','2','updated','inactive','7','changed','25','2','1000','9','4','0.3','100000000000000000002','1','numeric condition','alive','12','2','a# b#']);
if(process.argv.includes('--native')){
  const native=spawnSync(process.env.ZSHARP_NATIVE||fileURLToPath(new URL('../../build/Release/zsharp.exe',import.meta.url)),['run',fileURLToPath(new URL('./fixtures/Core.zsharp',import.meta.url))],{encoding:'utf8'});
  assert.equal(native.status,0,native.stderr);assert.deepEqual(native.stdout.trim().split(/\r?\n/),printed);
  console.log('PASS: identical output from desktop ZVM and bZVM for the shared language fixture');
}
invoke('bzvm_call','Main:Increment');invoke('bzvm_call','Main:Increment');invoke('bzvm_call','Main:Report');
assert.equal(printed.at(-1),'4');
console.log('PASS: typed parameters, returns, persistent state, callback parameters, arrays, Math, Regex and exact decimals');

printed.length = 0;
invoke('bzvm_start', fs.readFileSync(new URL('../../tests/fixtures/syntax/JsonDocument.zsharp', import.meta.url), 'utf8'),
  'JsonDocument');
assert.deepEqual(printed, [
  '900719925474099399003', 'alive', 'alive', '2', 'alive', 'dead', '123.4',
  String.raw`{"key space":"line\u000aend"}`, '0.01', '[[],[{"nested":-0.012}],true,null]',
  'null', String.raw`"quotes \" and slash \\"`
]);
console.log('PASS: JSON documents, optional and extra fields, nested arrays, serialization and exact numbers');

if (process.env.ZSHARP_EXPECT_GEN2 === '1') {
  for (const body of [
    'import ryp:browser_test.Rype.Utilities():',
    'noticed brain Start[] ( Print(Function.call(ryp:Rype.Utilities:Add[1, 2])): )',
    'noticed brain Start[] ( function Alias = ryp:Rype.Utilities:Add: )'
  ]) {
    const source = put('zsharp = type.script noticed room Main[] ( ' + body + ' )');
    const name = put('NativeRype');
    try {
      assert.equal(instance.exports.bzvm_load(source, name), 0, body);
      assert.match(decode(instance.exports.bzvm_error()), /RYPE requires a native desktop ZVM/);
    } finally {
      instance.exports.free(source);
      instance.exports.free(name);
    }
  }
  console.log('PASS: bZVM rejects native RYPE imports, calls and function references');
}
for (const api of ['ENV', 'Server', 'Crypto', 'SQL', 'Session']) {
  const source = put('zsharp = type.script noticed room Main[] ( import ZSharp.' + api + '(): )');
  const name = put('BackendImport');
  try {
    assert.equal(instance.exports.bzvm_load(source, name), 0, api);
    assert.match(decode(instance.exports.bzvm_error()), /native web APIs/, api);
  } finally {
    instance.exports.free(source);
    instance.exports.free(name);
  }
}
const exceptionScript = put('zsharp = type.script noticed room Main[] ( noticed brain Start[] ' +
  '( try ( throw("bad"): ) catch[Error] ( Print(Error): ) ) )');
const exceptionName = put('NativeExceptions');
try {
  assert.equal(instance.exports.bzvm_load(exceptionScript, exceptionName), 0);
  assert.match(decode(instance.exports.bzvm_error()), /try, catch, finally, and throw require a native ZVM/);
} finally {
  instance.exports.free(exceptionScript);
  instance.exports.free(exceptionName);
}
console.log('PASS: bZVM rejects native server APIs and exceptions during load');

for (const [declaration, body] of [
  ['import ZSharp.DLC():', ''],
  ['', 'Print(DLC.installed("extra_maps")):'],
]) {
  const script = put(`zsharp = type.script noticed room Main[] (
    ${declaration}
    noticed brain Start[] ( ${body} )
  )`);
  const name = put('NativeDlc');
  try {
    assert.equal(instance.exports.bzvm_start(script, name), 0);
    assert.match(decode(instance.exports.bzvm_error()), /DLC requires a native ZVM/);
  } finally {
    instance.exports.free(script);
    instance.exports.free(name);
  }
}
console.log('PASS: bZVM rejects native DLC imports and operations');

for (const body of [
  'zsharp = type.script:mod noticed room[Mod] Metadata[] ( import ZSharp.Mod(): )',
  'zsharp = type.script noticed room Main[] ( import ZSharp.Mod(): )',
  'zsharp = type.script noticed room[Mod] Details[] ( import game.Metadata(): noticed brain Details[] ( Mod.feed(["Script.zsharp"], ["Script.zsharp", "Title":"Example"]): ) )',
]) {
  const script = put(body);
  const name = put('NativeMod');
  try {
    assert.equal(instance.exports.bzvm_start(script, name), 0);
    assert.match(decode(instance.exports.bzvm_error()), /Mods require a native ZVM/);
  } finally {
    instance.exports.free(script);
    instance.exports.free(name);
  }
}
console.log('PASS: bZVM rejects mod definitions, submissions, and imports');

for (const payload of ['{"id":1,"id":2}', '[1,]', '["\\u0000"]', '1e1000000',
  '[' + Array(260).fill('1e65530').join(',') + ']']) {
  const source = 'zsharp = type.script noticed room Main[] ( import ZSharp.JSON(): ' +
    'noticed brain Start[] ( JSON Parsed = JSON.parse(\'\'\'' + payload + '\'\'\'): ) )';
  const script = put(source), name = put('InvalidJson');
  try {
    assert.equal(instance.exports.bzvm_start(script, name), 0, payload);
    assert.match(decode(instance.exports.bzvm_error()), /invalid JSON/, payload);
  } finally {
    instance.exports.free(script);
    instance.exports.free(name);
  }
}

printed.length = 0;
invoke('bzvm_start', `zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  Print(Math.degrees(Math.asin(-1))):
  Print(Math.degrees(Math.acos(-1))):
  Print(Math.degrees(Math.atan(-1))):
  Print(Math.degrees(Math.atan2(1, -1))):
  Print(Math.degrees(Math.atan2(-1, 0))):
  Print(Math.atan2(0, 0)):
  Print(Math.asin(0.0000000000001)):
 )
)`, 'InverseMath');
assert.equal(printed.length, 7);
for (const [index, expected] of [-90, 180, -45, 135, -90].entries()) {
  assert.ok(Math.abs(Number(printed[index]) - expected) < 1e-12, printed[index]);
}
assert.deepEqual(printed.slice(5), ['0', '0']);
console.log('PASS: inverse trig limits, atan2 quadrants, and zero formatting');

// Returned values survive both nested calls and task suspension.
printed.length=0;timers.length=0;
invoke('bzvm_start',`zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  number Answer = Function.call(WaitReturn:Main:Outer [7]):
  Print("answer " + Answer):
 )
 noticed number Outer[number N] (
  number Inner = Function.call(WaitReturn:Main:Inner [N]):
  feed(Inner + 1):
 )
 noticed number Inner[number N] (
  wait(5ms):
  feed(N * 2):
 )
)`,'WaitReturn');
assert.equal(printed.length,0);resume();assert.deepEqual(printed,['answer 15']);
console.log('PASS: typed parameters and nested returned values across waits');
// Nullable properties may return their declared type or null. Test both operand
// orders without treating empty text, zero or dead as an absent value.
printed.length=0;
const nullComparisons = [
  ['null == null', 'alive'], ['null != null', 'dead'],
  ['Device == null', 'dead'], ['Device != null', 'alive'],
  ['null == Device', 'dead'], ['null != Device', 'alive'],
  ['"" == null', 'dead'], ['"" != null', 'alive'],
  ['null == ""', 'dead'], ['null != ""', 'alive'],
  ['0 == null', 'dead'], ['0 != null', 'alive'],
  ['null == 0', 'dead'], ['null != 0', 'alive'],
  ['dead == null', 'dead'], ['dead != null', 'alive'],
  ['null == dead', 'dead'], ['null != dead', 'alive']
];
invoke('bzvm_start',`zsharp = type.script
noticed room Main[] (
 noticed brain Start[] (
  text Device = "Microphone":
  ${nullComparisons.map(([expression]) => `Print(${expression}):`).join('\n  ')}
  if[Device != null] ( Print("device present"): ) else ( Print("wrong"): )
 )
)`,'NullableEquality');
assert.deepEqual(printed,[...nullComparisons.map(([,expected]) => expected),'device present']);
console.log('PASS: null equality/inequality in both orders, including falsey non-null values');
