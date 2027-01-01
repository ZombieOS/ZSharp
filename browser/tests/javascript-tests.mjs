// Run the distributed loader and WASM in an isolated page. Only the DOM and clock are mocked.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import {setImmediate as flush} from 'node:timers/promises';
import vm from 'node:vm';

const loader = readFileSync(new URL('../dist/bzvm.js', import.meta.url), 'utf8');
const wasm = readFileSync(new URL('../dist/bzvm.wasm', import.meta.url));
const js = 'import ZSharp.JavaScript():';

async function page(body, {imports = js, extra = '', setup = '', globals = {}, allow, version} = {}) {
  const settings = `zsharp = type.settings
Project: "Browser test":
PID: "browser_test":
Version: [1.0.0.0]:
Authors: ["Tester"]:
Description: "Page functions":
ZSharp: [${version}]:
Dependencies ():`;
  const script = `zsharp = type.script
noticed room Main[] (
  ${imports}
  noticed brain Start[] ( ${body} )
  ${extra}
)`;
  const window = Object.assign(new EventTarget(), globals);
  const button = Object.assign(new EventTarget(), {id: 'button'});
  const dataset = {sources: 'false'};
  if (allow !== undefined) dataset.javascript = allow;
  const document = {
    currentScript: {src: 'http://localhost/bzvm.js', dataset}, readyState: 'complete',
    querySelectorAll: selector => selector === '[id]' ? [button] : [{textContent: script}]
  };
  const output = [], errors = [], timers = new Set();
  const started = Promise.withResolvers();
  window.addEventListener('bzvm:ready', () => started.resolve(true));
  window.addEventListener('bzvm:error', event => {errors.push(event.detail); started.resolve(false);});
  vm.runInNewContext(setup + '\n' + loader, {
    window, document, location: {href: 'http://localhost/'}, URL, TextEncoder, TextDecoder,
    CustomEvent, Event, WebAssembly, AbortController, console: {log: text => output.push(text), error() {}},
    setTimeout(callback, delay) {const timer = {callback, delay}; timers.add(timer); return timer;},
    clearTimeout: timer => timers.delete(timer),
    fetch: async url => {
      if (String(url).endsWith('.wasm')) return {ok: true, arrayBuffer: async () => wasm};
      if (version && String(url).endsWith('.zsettings')) return {ok: true, text: async () => settings};
      return {ok: false, status: 404};
    }
  }, {filename: 'bzvm.js', contextCodeGeneration: {strings: false}});
  const watchdog = setTimeout(() => started.reject(new Error('bZVM did not start')), 5000);
  const ready = await started.promise.finally(() => clearTimeout(watchdog));
  await flush();
  return {ready, output, errors, timers, window,
    click() {button.dispatchEvent(new Event('click'));},
    close() {window.dispatchEvent(new Event('pagehide'));},
    async fire(delay) {
      const timer = [...timers].find(t => t.delay === delay);
      assert.ok(timer, 'Missing timer ' + delay);
      timers.delete(timer);
      timer.callback();
      await flush();
    }
  };
}

test('await calls page functions without dynamic evaluation and preserves receiver and value types', async () => {
  const result = await page(`
    text Result = await JavaScript.call("getGreeting", ["Alex"]):
    Print(Result):
    number Count = 1 + await JavaScript.call("api.total", [2, 1 + 2]):
    status Ready = await JavaScript.call("echo", [alive]):
    Print(Count):
    Print(Ready):
    Print(await JavaScript.call("echo", [null])):
    await JavaScript.call("save", [Result, Count, dead]):
    Print(await JavaScript.call("saved", [])):
    Print(await JavaScript.call("empty", [])):
  `, {setup: `
    window.getGreeting = async name => "Hello, " + name + "!";
    window.api = {base: 4, total(a, b) {return this.base + a + b;}};
    window.echo = x => Promise.resolve(x);
    window.save = (...args) => {window.record = JSON.stringify(args);};
    window.saved = () => window.record;
    window.empty = () => {};
  `});
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, ['Hello, Alex!', '10', 'alive', 'null', '["Hello, Alex!",10,false]', 'null']);
  assert.equal(result.timers.size, 0);
});

test('JSON values cross in both directions including mixed arrays and Unicode', async () => {
  const result = await page(`
    JSON Data = await JavaScript.call("load", []):
    Print(Data.names[0]):
    Print(JSON.stringify(await JavaScript.call("echo", [Data]))):
  `, {imports: js + ' import ZSharp.JSON():', setup: `
    window.load = async () => ({names: ['Zoë 🌐', 3, null, false]});
    window.echo = value => value;
  `});
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, ['Zoë 🌐', '{"names":["Zoë 🌐",3,null,false]}']);
});

test('typed arrays round-trip and unsafe numbers do not reach page functions', async () => {
  const result = await page(`
    text() Names = await JavaScript.call("list", []):
    Print(Names[1]):
    Print(await JavaScript.call("first", [Names])):
    await JavaScript.call("save", [9007199254740993]):
  `, {setup: `
    window.list = async () => ["Alex", "Sam"];
    window.first = names => names[0];
    window.save = () => {window.saved = true;};
  `});
  assert.deepEqual(result.output, ['Sam', 'Alex']);
  assert.equal(result.window.saved, undefined);
  assert.equal(result.errors.length, 1);
  assert.match(result.errors[0], /safe integer range/);
});

test('empty allowlist and dynamic code targets are rejected before invocation', async () => {
  for (const [name, allow] of [['save', ''], ['eval'], ['alias'], ['setTimeout'], ['Function']]) {
    const result = await page(`await JavaScript.call("${name}", []): Print("unexpected"):`, {
      allow, setup: `
        window.save = () => {window.called = true;};
        window.eval = window.alias = () => {window.called = true;};
        window.setTimeout = window.Function = () => {window.called = true;};
      `
    });
    assert.equal(result.window.called, undefined);
    assert.deepEqual(result.output, []);
    assert.match(result.errors[0], /not permitted|dynamic code/);
  }
});

test('nested awaits preserve the calling frame, operands, locals and a subsequent wait', async () => {
  const result = await page('Print("start " + Function.call(Main:Main:Join ["Alex"])):', {
    extra: `noticed text Join[text Name] (
      text Answer = await JavaScript.call("wrap", [Name, await JavaScript.call("suffix", [])]):
      wait(5ms):
      feed(Answer + "!"):
    )`,
    setup: 'window.wrap = (a,b) => a + b; window.suffix = () => Promise.resolve(" Jr");'
  });
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, []);
  await result.fire(5);
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, ['start Alex Jr!']);
});

const clickHandler = 'Browser.button.clicked: ( Print(await JavaScript.call("request", [])): ):';
test('room initializers finish before Start, and a page function can trigger another browser task', async () => {
  const result = await page(`
    Browser.button.clicked: ( Print("click"): ):
    Print(Greeting + await JavaScript.call("notify", [])):
  `, {
    imports: js + ' import ZSharp.Browser(): noticed text Greeting = await JavaScript.call("hello", []):',
    setup: `window.hello = async () => 'Hi';
      window.notify = () => {
        document.querySelectorAll('[id]')[0].dispatchEvent(new Event('click'));
        return '!';
      };`
  });
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, ['click', 'Hi!']);
});

test('a rejected room initializer never starts entry scripts or announces readiness', async () => {
  const result = await page('Print("unexpected"):', {
    imports: js + ' noticed text Greeting = await JavaScript.call("hello", []):',
    setup: 'window.hello = async () => { throw new Error("startup failed") };'
  });
  assert.equal(result.ready, false);
  assert.deepEqual(result.output, []);
  assert.equal(result.errors.length, 1);
  assert.match(result.errors[0], /startup failed/);
  assert.equal(result.timers.size, 0);
});

test('parallel clicks can finish in reverse order, fail in isolation and recover', async () => {
  const requests = [];
  const result = await page(clickHandler, {imports: js + ' import ZSharp.Browser():', globals: {
    request() {const task = Promise.withResolvers(); requests.push(task); return task.promise;}
  }});
  result.click(); result.click(); result.click(); await flush();
  assert.equal(requests.length, 3);
  requests[2].resolve('third'); requests[1].reject(new Error('offline')); await flush();
  requests[0].resolve('first'); await flush();
  assert.deepEqual(result.output, ['third', 'first']);
  assert.equal(result.errors.length, 1);
  assert.match(result.errors[0], /request.*offline/i);
  result.click(); await flush();
  requests[3].resolve('recovered'); await flush();
  assert.deepEqual(result.output, ['third', 'first', 'recovered']);
  assert.equal(result.timers.size, 0);
});

test('late settlements after a timeout or pagehide never resume a stale task', async () => {
  const a = Promise.withResolvers(), b = Promise.withResolvers();
  const result = await page(clickHandler, {imports: js + ' import ZSharp.Browser():',
    globals: {request: () => a.promise}});
  result.click(); await flush();
  await result.fire(30000);
  assert.equal(result.errors.length, 1);
  assert.match(result.errors[0], /time/i);
  result.window.request = () => b.promise;
  result.click(); await flush();
  assert.equal(result.timers.size, 1);
  result.close();
  assert.equal(result.timers.size, 0);
  a.resolve('late'); b.reject(new Error('closed')); await flush();
  assert.deepEqual(result.output, []);
  assert.equal(result.errors.length, 1);
});

test('failed requests release their slots across more than 256 clicks', async () => {
  const result = await page(clickHandler, {imports: js + ' import ZSharp.Browser():',
    globals: {request: () => Promise.reject(new Error('expected failure'))}});
  for (let i = 0; i < 260; i++) {
    result.click();
    await flush();
  }
  assert.equal(result.errors.length, 260);
  assert.ok(result.errors.every(error => error.includes('expected failure')));
  result.window.request = () => 'ok';
  result.click(); await flush();
  assert.deepEqual(result.output, ['ok']);
  assert.equal(result.timers.size, 0);
});

test('allowlist checks exact names and resolution never calls getters or inherited methods', async () => {
  for (const [name, allow] of [['blocked', 'api.ok blocked.more'], ['api.hidden'], ['api.inherited'], ['missing']]) {
    const result = await page(`await JavaScript.call("api.ok", []): await JavaScript.call("${name}", []): Print("bad"):`, {
      allow, setup: `
        window.blocked = () => {window.called = true;};
        window.api = Object.create({inherited: window.blocked});
        window.api.ok = () => {window.allowed = true;};
        Object.defineProperty(window.api, 'hidden', {get: window.blocked});
      `
    });
    assert.equal(result.window.allowed, true, String(result.errors));
    assert.equal(result.window.called, undefined);
    assert.deepEqual(result.output, []);
    assert.equal(result.errors.length, 1);
    assert.ok(result.errors[0].includes(name), result.errors[0]);
  }
});

test('invalid JavaScript values and thrown errors stop only the current task', async () => {
  for (const expression of ['NaN', 'Infinity', '3n', '() => 0', 'new Date()', 'Symbol()', 'cyclic',
                            '"a\\0b"', '"x".repeat(1048576)', 'Number.MAX_SAFE_INTEGER + 1',
                            '(() => { throw new Error("sync failure"); })()']) {
    const result = await page('Print(await JavaScript.call("bad", [])): Print("continued"):', {
      setup: `const cyclic = {}; cyclic.self = cyclic; window.bad = () => (${expression});`
    });
    assert.deepEqual(result.output, [], expression);
    assert.equal(result.errors.length, 1, expression);
    assert.match(result.errors[0], /bad/, expression);
    if (expression.includes('throw')) assert.match(result.errors[0], /sync failure/);
    assert.equal(result.timers.size, 0);
  }
});

test('missing import and invalid syntax are rejected before Start runs', async () => {
  for (const [imports, call, diagnostic] of [
    ['', 'await JavaScript.call("echo", [])', /import ZSharp\.JavaScript/],
    [js, 'JavaScript.call("echo", [])', /await/],
    [js, 'await JavaScript.call(Name, [])', /function name/],
    [js, 'await JavaScript.call("echo", 1)', /arguments/],
    [js, 'await JavaScript.call("echo", [1,])', /expression/],
    [js, 'await JavaScript.call("echo", [' + '1,'.repeat(64) + '1])', /64/],
    ...['', 'api..echo', 'a'.repeat(256), 'api.__proto__.echo', 'constructor', 'api.prototype.echo']
      .map(name => [js, `await JavaScript.call("${name}", [])`, /function name/])
  ]) {
    const result = await page(`Print("bad"): ${call}:`, {imports});
    assert.equal(result.ready, false, call);
    assert.deepEqual(result.output, []);
    assert.equal(result.errors.length, 1);
    assert.match(result.errors[0], diagnostic);
  }
});

test('ordinary await identifiers and valid boundary values remain usable', async () => {
  const name = '$'.repeat(255);
  const args = Array.from({length: 64}, (_, i) => i).join(',');
  const result = await page(`
    text await = "ok":
    Print(await):
    Print(await JavaScript.call("${name}", [${args}])):
  `, {globals: {[name]: (...values) => values.length + values[63]}});
  assert.deepEqual(result.errors, []);
  assert.deepEqual(result.output, ['ok', '127']);
});

test('projects must opt into Generation 2 before using the page bridge', async () => {
  const body = 'Print(await JavaScript.call("answer", [])):';
  const globals = {answer: () => 42};
  const old = await page(body, {version: '1.5.0.0', globals});
  assert.equal(old.ready, false);
  assert.match(old.errors[0], /2\.0\.0\.0|Generation 2/);
  assert.deepEqual(old.output, []);
  const current = await page(body, {version: '2.0.0.0', globals});
  assert.deepEqual(current.errors, []);
  assert.deepEqual(current.output, ['42']);
});
