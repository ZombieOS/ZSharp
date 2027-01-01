/* Z# 2.0.0.0 browser loader. WebAssembly runs the Z# program. */
(() => {
  "use strict";
  const loader = document.currentScript;
  const wasmURL = new URL("bzvm.wasm", loader?.src || location.href);
  const encoder = new TextEncoder(), decoder = new TextDecoder();
  const report = error => {
    console.error("[bZVM]", error);
    window.dispatchEvent(new CustomEvent("bzvm:error", {detail: String(error.message || error)}));
  };
  let dispose = () => {};
  async function boot() {
    const scripts = [...document.querySelectorAll('script[type="text/zsharp"]')];
    if (!scripts.length) return;
    // View-only authored sources: never parse or execute Z# as JavaScript.
    // An empty script anchors a source map containing the exact original text.
    const exposeSource = module => {
      if (loader?.dataset?.sources === 'false') return;
      try {
        const url = new URL(module.url, location.href);
        url.search = ''; url.hash = '';
        if (!/\.zsharp$/i.test(url.pathname)) url.pathname += '/' + module.name + '.zsharp';
        const original = url.href, generated = original + '.bzvm-view.js';
        const map = {version:3,file:generated,sources:[original],sourcesContent:[module.source],names:[],mappings:'AAAA'};
        new Function('/* bZVM source viewer only; execution remains in WebAssembly. */\n' +
          '//# sourceURL=' + generated + '\n' +
          '//# sourceMappingURL=data:application/json;charset=utf-8,' + encodeURIComponent(JSON.stringify(map)))();
      } catch (_) {
        // CSP may disallow dynamic JavaScript. Source viewing is optional;
        // never weaken CSP or prevent the actual WebAssembly runtime starting.
      }
    };
    const bindings = new Map();
    const timers = new Map();
    let stopped = false;
    let instance, hostError;
    let project;
    let readySent = false;
    let awaitingPageStartup = false;
    const announceReady = () => {
      if (stopped || readySent) return;
      // Existing pages can use ready to supply data for a pending JSON.load.
      // Only defer it when a page function suspends room initialization.
      if ((awaitingPageStartup || jsCalls.size) && instance.exports.bzvm_initializing?.()) {
        awaitingPageStartup = true;
        return;
      }
      readySent = true;
      window.dispatchEvent(new CustomEvent("bzvm:ready", {detail: {project}}));
    };
    const resumeError = error => {
      if (!readySent) dispose();
      report(error);
    };
    const jsonFiles = new Map();
    const requests = new Map(), sockets = new Map();
    const jsCalls = new Map();
    const allowedNames = loader?.dataset?.javascript;
    const jsAllowlist = allowedNames === undefined ? null : new Set(allowedNames.split(/[\s,]+/));
    const jsonFile = path => {
      if (!path || /[\u0000-\u001f]/.test(path) || path.includes('\\') || path.includes('%') || path.includes('?') || path.includes('#') ||
          path.split('/').some(part => !part || part === '.' || part === '..' || part.includes(':')))
        throw new Error('JSON.load requires a safe project-relative path');
      const root = new URL(project?.root || './', document.baseURI || location.href);
      const url = new URL(path, root);
      if (url.origin !== new URL(location.href).origin || !url.pathname.startsWith(root.pathname))
        throw new Error('JSON file must stay inside the same-origin project');
      let entry = jsonFiles.get(url.href);
      if (!entry) {
        if(jsonFiles.size >= 128) throw new Error('Browser JSON file cache exceeds 128 files');
        entry = {source: null, error: null, controller: new AbortController()};
        entry.promise = (async () => {
          const timeout=setTimeout(()=>entry.controller.abort(),15000);
          try {
            const response = await fetch(url.href, {credentials: 'same-origin', redirect: 'error', signal:entry.controller.signal});
            entry.status=response.status;
            if(!response.ok)throw new Error(`JSON download failed: HTTP ${response.status}`);
            const reader = response.body?.getReader();
            let size=0, chunks=[];
            if(reader) {
              try {for(;;){const {value,done}=await reader.read();if(done)break;size+=value.length;
                if(size>=65536){await reader.cancel();throw new Error('JSON file exceeds 64 KiB');}chunks.push(value);}}
              finally {reader.releaseLock();}
              const bytes=new Uint8Array(size);let offset=0;for(const chunk of chunks){bytes.set(chunk,offset);offset+=chunk.length;}
              entry.source=new TextDecoder('utf-8',{fatal:true}).decode(bytes);
            } else {entry.source=await response.text();if(encoder.encode(entry.source).length>=65536)throw new Error('JSON file exceeds 64 KiB');}
            if(entry.source.includes('\0'))throw new Error('JSON file contains an unsupported NUL');
          } catch(error) {entry.error=error;}
          finally {clearTimeout(timeout);}
        })();
        jsonFiles.set(url.href, entry);
      }
      return entry;
    };
    const memory = () => new Uint8Array(instance.exports.memory.buffer);
    const read = pointer => {
      const bytes = memory(); let end = pointer;
      while (end < bytes.length && bytes[end]) end++;
      return decoder.decode(bytes.subarray(pointer, end));
    };
    const allocate = value => {
      const bytes = encoder.encode(value), pointer = instance.exports.malloc(bytes.length + 1);
      if (!pointer) throw new Error("bZVM allocation failed");
      memory().set(bytes, pointer); memory()[pointer + bytes.length] = 0;
      return pointer;
    };
    const guard = (callback, fallback) => (...args) => {
      try { return callback(...args); } catch (error) { hostError = error; return fallback; }
    };
    const keys = new Map(), inputSessions = new Map();
    const pointer = {xpos: 0, ypos: 0};
    const keyboard = (event, held) => {
      const name = String(event.key || '').toLowerCase();
      const key = keys.get(name) || {held: false, pressed: 0, released: 0};
      if (key.held !== held) { key.held = held; key[held ? 'pressed' : 'released']++; }
      keys.set(name, key);
    };
    const keydown = event => keyboard(event, true), keyup = event => keyboard(event, false);
    const blur = () => { for (const key of keys.values()) if (key.held) {key.held=false;key.released++;} };
    const move = event => {pointer.xpos=event.clientX;pointer.ypos=event.clientY;};
    dispose = () => {
      if (stopped) return;
      stopped = true;
      for (const entry of jsonFiles.values()) entry.controller.abort();
      jsonFiles.clear();
      for (const request of requests.values()) {
        clearTimeout(request.timer); request.active = false; request.controller.abort();
      }
      for (const entry of sockets.values()) try { entry.socket.close(1000); } catch (_) {}
      requests.clear(); sockets.clear();
      for (const call of jsCalls.values()) { clearTimeout(call.timer); clearTimeout(call.yieldTimer); }
      jsCalls.clear();
      for (const timer of timers.values()) clearTimeout(timer);
      timers.clear(); instance?.exports.bzvm_cancel();
      for (const unbind of bindings.values()) unbind();
      bindings.clear();
      window.removeEventListener?.('keydown', keydown); window.removeEventListener?.('keyup', keyup);
      window.removeEventListener?.('blur', blur); window.removeEventListener?.('pointermove', move);
      window.removeEventListener?.('pagehide', dispose);
      inputSessions.clear();
    };
    window.addEventListener('pagehide', dispose, {once:true});
    window.addEventListener('keydown', keydown); window.addEventListener('keyup', keyup);
    window.addEventListener('blur', blur); window.addEventListener('pointermove', move);
    let platform = null;
    const nav = globalThis.navigator;
    const ua = nav?.userAgent || '';
    let os = /ZombieOS|\bZOS\b/i.test(ua) ? 'zos' : /Android/i.test(ua) ? 'android' :
      /iPhone|iPad|iPod/i.test(ua) || (/Macintosh/i.test(ua) && nav?.maxTouchPoints > 1) ? 'ios' :
      /Windows/i.test(ua) ? 'windows' : /Macintosh|Mac OS/i.test(ua) ? 'mac' : /Linux|CrOS/i.test(ua) ? 'linux' : null;
    let architecture = /aarch64|arm64/i.test(ua) ? 'arm64' : /x86_64|x64|Win64|WOW64/i.test(ua) ? 'x8664' : '';
    let version = /Windows NT 6\.1/.test(ua) ? '7' : /Windows NT 6\.2/.test(ua) ? '8' : /Windows NT 6\.3/.test(ua) ? '81' : '';
    if (nav?.userAgentData?.getHighEntropyValues) {
      try {
        const hints = await Promise.race([nav.userAgentData.getHighEntropyValues(['architecture','bitness','platformVersion']),
          new Promise(resolve => setTimeout(() => resolve(null), 150))]);
        if (hints) {
          if (hints.bitness === '64') architecture = hints.architecture === 'arm' ? 'arm64' : hints.architecture === 'x86' ? 'x8664' : architecture;
          const major = Number.parseInt(hints.platformVersion, 10);
          if (os === 'windows' && major >= 1) version = major >= 13 ? '11' : '10';
        }
      } catch (_) { /* Restricted hints leave a less specific platform. */ }
    }
    platform = os ? (os === 'windows' && version ? 'win' + version : os) + architecture : null;
    const elements = id => {
      const selector = /^([^\[]+)(?:\[(\*|\d+)\])?$/.exec(id);
      if (!selector) throw new Error('Invalid Browser element selector');
      const matches = [...document.querySelectorAll('[id]')].filter(node => node.id === selector[1]);
      if (!selector[2] && !matches.length) throw new Error(`HTML ID '${selector[1]}' was not found`);
      return selector[2] === '*' ? matches : matches.slice(0, Number(selector[2] || 1));
    };
    const resolve = path => {
      const parts = path.split(".");
      if (parts[0] !== "Browser" || parts.length < 3) throw new Error("Invalid Browser path");
      if (parts[1] === 'page' && parts[2] === 'title') return {nodes:[document],property:'title'};
      if (/^readelement\[title\]$/.test(parts[2]) &&
          (parts[1] === 'page' || parts[1] === new URL(location.href).pathname.split('/').at(-1)?.replace(/\.html$/, '')))
        return {nodes:[document],property:'title'};
      const nodes = elements(parts[1]), multiple = parts[1].includes('[');
      const attribute = /^(?:getattr|readattr|setattr)\[([A-Za-z_][A-Za-z_0-9]*)\]$/.exec(parts[2]);
      if (attribute && parts.length === 3) return {nodes,multiple,attribute:attribute[1]};
      if (parts.length === 4 && parts[2] === 'style') return {nodes,multiple,style:parts[3]};
      const property = {content:'textContent',html:'innerHTML',value:'value',getInput:'value',getOption:'value'}[parts[2]];
      if (parts.length !== 3 || !property) throw new Error(`Unsupported Browser property: ${path}`);
      if(property === 'value' && nodes.some(node => !('value' in node))) throw new Error('Element has no input value');
      return {nodes,multiple,property};
    };
    let requestSerial=0;
    const dispatch = (target,args=[]) => {
      if(!target || stopped)return;
      let t=0,a=0;
      try {
        hostError=undefined;t=allocate(target);a=allocate(JSON.stringify(args));
        if(!instance.exports.bzvm_event(t,a))throw hostError||new Error(read(instance.exports.bzvm_error()));
      }catch(error){report(error);}
      finally{if(t)instance.exports.free(t);if(a)instance.exports.free(a);}
    };
    const textArgument=(value,label)=>{if(typeof value!=='string')throw new Error(label+' must be text');return value;};
    const network = (operation,args) => {
      if(stopped)throw new Error('Page has stopped');
      if(operation==='HTTP.request') {
        const options=Object.fromEntries(Array.from({length:args.length/2},(_,i)=>[args[i*2],args[i*2+1]]));
        try {
          const name=options.name??'Request'+(++requestSerial),url=new URL(textArgument(options.url,'URL'),location.href);
          textArgument(name,'Request name');
          if(!name.length || name.length>256)throw new Error('HTTP request name must be 1 to 256 characters of text');
          if(!['http:','https:'].includes(url.protocol))throw new Error('HTTP URL must use http:// or https://');
          if(url.username||url.password)throw new Error('Credentials in URLs are not supported');
          if(url.hash)throw new Error('Network URLs cannot contain fragments');
          if(requests.get(name)?.active)throw new Error('HTTP request name is already active: '+name);
          if([...requests.values()].filter(r=>r.active).length>=32)throw new Error('At most 32 active HTTP requests');
          const method=(options.method||'GET').toUpperCase(),timeout=options.timeout??30000;
          if(!['GET','POST','PUT','PATCH','DELETE','HEAD','OPTIONS'].includes(method))throw new Error('Unsupported HTTP method');
          if(!Number.isFinite(timeout)||timeout<1||timeout>300000)throw new Error('HTTP timeout must be 1..300000 ms');
          const headers=typeof options.headers==='string'?JSON.parse(options.headers):options.headers||{};
          if(!headers || Array.isArray(headers)||typeof headers!=='object'||Object.values(headers).some(v=>typeof v!=='string'))
            throw new Error('HTTP headers must be a JSON object of text values');
          const credentials=options.credentials??'omit',redirect=options.redirect??'none';
          const responseEncoding=options.responseEncoding??'text';
          if(!['omit','same-origin'].includes(credentials))throw new Error('HTTP credentials must be "omit" or "same-origin"');
          if(!['none','same-origin'].includes(redirect))throw new Error('HTTP redirect must be "none" or "same-origin"');
          if(!['text','hex'].includes(responseEncoding))throw new Error('HTTP responseEncoding must be "text" or "hex"');
          const sameOrigin=credentials==='same-origin'||redirect==='same-origin';
          if(sameOrigin && url.origin!==new URL(location.href).origin)
            throw new Error('HTTP credentials and redirects are restricted to the page origin');
          let body=options.body;
          if(body!==undefined && typeof body!=='string')throw new Error('HTTP body must be text');
          if(options.bodyHex!==undefined) {
            if(body!==undefined)throw new Error('HTTP request accepts either body or bodyHex');
            const hex=options.bodyHex;
            if(typeof hex!=='string' || hex.length%2 || hex.length>2097152 || /[^0-9a-fA-F]/.test(hex))
              throw new Error('HTTP bodyHex requires hexadecimal pairs for up to 1 MiB of bytes');
            body=new Uint8Array(hex.length/2);
            for(let index=0;index<body.length;index++)body[index]=parseInt(hex.slice(2*index,2*index+2),16);
          }
          if(typeof body==='string' && encoder.encode(body).length>1048576)throw new Error('HTTP body exceeds 1 MiB');
          if(body?.length && (method==='GET'||method==='HEAD'))throw new Error('GET/HEAD requests cannot have a body');
          const controller=new AbortController(),request={active:true,controller,headers:'{}',reason:null};
          requests.set(name,request);
          const timer=setTimeout(()=>{request.reason='Request timed out';controller.abort();},timeout);
          Promise.resolve().then(()=>fetch(url.href,{method,headers,body:body?.length?body:undefined,signal:controller.signal,
            credentials,mode:sameOrigin?'same-origin':'cors',redirect:redirect==='none'?'error':'follow'})).then(async response=>{
            const size=Number(response.headers.get('content-length'));
            if(response.body && size>1048576) {
              await response.body.cancel();
              throw new Error('HTTP response exceeds 1 MiB');
            }
            let bytes;
            if(response.body?.getReader) {
              const reader=response.body.getReader(),chunks=[];let total=0;
              try {for(;;){const {done,value}=await reader.read();if(done)break;total+=value.byteLength;
                if(total>1048576){await reader.cancel();throw new Error('HTTP response exceeds 1 MiB');}chunks.push(value);}}
              finally{reader.releaseLock();}
              bytes=new Uint8Array(total);let offset=0;for(const chunk of chunks){bytes.set(chunk,offset);offset+=chunk.byteLength;}
            } else {
              bytes=new Uint8Array(await response.arrayBuffer());
              if(bytes.length>1048576)throw new Error('HTTP response exceeds 1 MiB');
            }
            let result;
            if(responseEncoding==='hex') {
              const digits='0123456789abcdef';
              result='';
              for(const byte of bytes)result+=digits[byte>>4]+digits[byte&15];
            } else {
              if(bytes.includes(0))throw new Error('HTTP body contains NUL bytes; use responseEncoding: "hex"');
              result=decoder.decode(bytes);
            }
            if(!request.active)return;
            request.headers=JSON.stringify(Object.fromEntries(response.headers.entries()));
            request.active=false;clearTimeout(timer);dispatch(options.onResponse,[response.status,result]);
          }).catch(error=>{
            if(!request.active)return;request.active=false;clearTimeout(timer);
            dispatch(options.onError,[request.reason||String(error.message||error)]);
          });
          request.timer=timer;request.error=options.onError;
          while(requests.size>128){const old=[...requests].find(([,r])=>!r.active);if(!old)break;requests.delete(old[0]);}
          return null;
        } catch(error) {
          Promise.resolve().then(()=>dispatch(options.onError,[String(error.message||error)]));
          return null;
        }
      }
      if(operation==='HTTP.requestCancel') {
        const request=requests.get(textArgument(args[0],'Request name'));
        if(!request)throw new Error('Unknown HTTP request');
        if(request.active){request.reason='Request cancelled';request.controller.abort();}
        return null;
      }
      if(operation==='HTTP.responseHeaders') {
        const request=requests.get(textArgument(args[0],'Request name'));
        if(!request)throw new Error('Unknown HTTP request');return request.headers;
      }
      const method=operation.split('.')[1];
      if(method==='connect') {
        const url=new URL(textArgument(args[0],'Socket URL')),name=textArgument(args[1],'Socket name');
        if(!['ws:','wss:'].includes(url.protocol))throw new Error('Websocket requires ws:// or wss://');
        if(url.username||url.password)throw new Error('Credentials in socket URLs are not supported');
        if(sockets.has(name)&&sockets.get(name).socket.readyState!==3)throw new Error('Socket name is already in use');
        if([...sockets.values()].filter(s=>s.socket.readyState!==3).length>=32)throw new Error('At most 32 sockets');
        const socket=new WebSocket(url.href),entry={socket,callbacks:{},state:'connecting'};
        sockets.set(name,entry);
        socket.addEventListener('open',()=>{entry.state='open';dispatch(entry.callbacks.connected);});
        socket.addEventListener('message',event=>{
          if(typeof event.data!=='string'){dispatch(entry.callbacks.error,['Binary WebSocket messages are not supported']);return;}
          if(encoder.encode(event.data).length>1048576){dispatch(entry.callbacks.error,['Socket message exceeds 1 MiB']);socket.close(1009);return;}
          dispatch(entry.callbacks.callback,[event.data]);
        });
        socket.addEventListener('error',()=>dispatch(entry.callbacks.error,['WebSocket connection failed']));
        socket.addEventListener('close',event=>{entry.state='closed';dispatch(entry.callbacks.closed,[event.code,event.reason]);});
        return null;
      }
      const entry=sockets.get(textArgument(args[0],'Socket name'));
      if(!entry)throw new Error('Unknown socket name');
      if(['callback','connected','error','closed'].includes(method)){
        entry.callbacks[method]=textArgument(args[1],'Callback target');return null;
      }
      if(method==='state')return entry.state;
      if(method==='send'){
        const message=textArgument(args[1],'Socket message');
        if(entry.socket.readyState!==1)throw new Error('Socket must be open before sending');
        if(encoder.encode(message).length>1048576||entry.socket.bufferedAmount>1048576)throw new Error('Socket send buffer/message exceeds 1 MiB');
        entry.socket.send(message);return null;
      }
      if(method==='close'){entry.state='closing';entry.socket.close(1000);return null;}
      throw new Error('Unknown network operation');
    };
    // Resolve literal paths without evaluating source, following prototypes or
    // invoking accessors. A method must receive the object that owns it.
    const invokePage = (name, args) => {
      if (jsAllowlist && !jsAllowlist.has(name)) throw new Error('not permitted by data-javascript');
      let owner, fn = window;
      for (const key of name.split('.')) {
        if (!/^[A-Za-z_$][A-Za-z0-9_$]*$/.test(key) ||
            ['constructor', 'prototype', '__proto__'].includes(key)) throw new Error('invalid function name');
        owner = fn;
        const property = owner != null && Object.getOwnPropertyDescriptor(owner, key);
        if (!property || !Object.hasOwn(property, 'value')) throw new Error('missing function or inaccessible property');
        fn = property.value;
      }
      if (typeof fn !== 'function') throw new Error('target is not a function');
      if (['eval', 'Function', 'setTimeout', 'setInterval'].some(
          key => fn === Object.getOwnPropertyDescriptor(window, key)?.value))
        throw new Error('dynamic code entry points are not supported');
      return Reflect.apply(fn, owner, args);
    };
    const checkNumber = value => {
      if (typeof value === 'number' && (!Number.isFinite(value) ||
          (Number.isInteger(value) && !Number.isSafeInteger(value)))) {
        throw new Error('expected a finite number within the JavaScript safe integer range; use text for large IDs');
      }
      return value;
    };
    // Only plain JSON data crosses into WASM. Reject unsupported values rather
    // than silently dropping fields, calling toJSON or converting NaN to null.
    const encodePageValue = value => {
      const limit = 1048576, seen = new Set();
      let remaining = limit;
      const copy = (item, depth) => {
        if (--remaining < 0 || depth > 33) throw new Error('result exceeds the size or nesting limit');
        if (item === null || typeof item === 'boolean') return item;
        if (typeof item === 'number') return checkNumber(item);
        if (typeof item === 'string') {
          if ((remaining -= item.length) < 0) throw new Error('result exceeds 1 MiB');
          if (item.includes('\0')) throw new Error('NUL is not supported in Z# text');
          return item;
        }
        if (typeof item !== 'object') throw new Error('result must be JSON-compatible');
        if (seen.has(item)) throw new Error('cyclic result');
        seen.add(item);
        const array = Array.isArray(item), proto = Object.getPrototypeOf(item);
        if (!array && proto !== null && proto !== Object.prototype)
          throw new Error('expected a plain object or array');
        if (array && item.length > 65536) throw new Error('too many array items');
        const keys = array ? null : Object.keys(item);
        if (keys && keys.length > 4096) throw new Error('too many object fields');
        const target = array ? [] : Object.create(null);
        const length = array ? item.length : keys.length;
        for (let i = 0; i < length; i++) {
          const key = array ? i : keys[i];
          if (!array && ((remaining -= key.length) < 0 || key.includes('\0')))
            throw new Error('invalid or oversized result key');
          const property = Object.getOwnPropertyDescriptor(item, key);
          if (!property || !Object.hasOwn(property, 'value')) throw new Error('expected plain data properties');
          target[key] = copy(property.value, depth + 1);
        }
        seen.delete(item);
        return target;
      };
      const encoded = JSON.stringify(copy(value === undefined ? null : value, 0));
      if (encoder.encode(encoded).length > limit) throw new Error('result exceeds 1 MiB');
      return encoded;
    };
    const settlePageCall = (task, call, success, payload) => {
      if (stopped || jsCalls.get(task) !== call) return;
      jsCalls.delete(task);
      clearTimeout(call.timer);
      let pointer = 0;
      try {
        hostError = undefined;
        try { pointer = allocate(payload); } catch { success = false; }
        if (!instance.exports.bzvm_js_settle(task, +success, pointer))
          throw hostError || new Error(read(instance.exports.bzvm_error()));
        announceReady();
      } catch (error) { resumeError(error); }
      finally { if (pointer) instance.exports.free(pointer); }
    };
    const startPageCall = (task, namePointer, argsPointer, wantsValue) => {
      if (stopped || jsCalls.has(task)) return 0;
      const name = read(namePointer), encoded = read(argsPointer);
      const call = {};
      call.timer = setTimeout(() => settlePageCall(task, call, false, 'timed out after 30 seconds'), 30000);
      jsCalls.set(task, call);
      // Unwind the WASM stack before page code can trigger another DOM event.
      // Yield periodically so a loop of immediate results cannot starve rendering.
      const session = inputSessions.get(task);
      const invoke = () => {
        if (stopped || jsCalls.get(task) !== call) return;
        const args = JSON.parse(encoded, (_, value) => checkNumber(value));
        return invokePage(name, args);
      };
      const ready = session && ++session.calls % 64 === 0
        ? new Promise(resolve => { call.yieldTimer = setTimeout(resolve, 0); }) : Promise.resolve();
      ready.then(invoke).then(value => {
        if (stopped || jsCalls.get(task) !== call) return;
        settlePageCall(task, call, true, wantsValue ? encodePageValue(value) : 'null');
      }).catch(error => {
        let message = 'page function failed';
        try { message = String(error?.message ?? error).slice(0, 512).replaceAll('\0', ' '); } catch {}
        settlePageCall(task, call, false, message);
      });
      return 1;
    };
    const imports = {bzvm: {
      javascript: guard(startPageCall, 0),
      network: guard((operation,argumentsPointer,output,capacity) => {
        const result=JSON.stringify(network(read(operation),JSON.parse(read(argumentsPointer))));
        const bytes=encoder.encode(result);
        if(bytes.length>=capacity)throw new Error("Network result exceeds buffer");
        memory().set(bytes,output);memory()[output+bytes.length]=0;return 1;
      },0),
      now: () => globalThis.performance?.now?.() ?? Date.now(),
      input_session: (task, begin) => {
        if(begin) inputSessions.set(task, {base:new Map([...keys].map(([name,key]) => [name,{pressed:key.pressed,released:key.released}])),sites:new Map(),calls:0});
        else {
          inputSessions.delete(task);
          const call = jsCalls.get(task);
          if (call) { clearTimeout(call.timer); clearTimeout(call.yieldTimer); jsCalls.delete(task); }
        }
      },
      wall_time: () => Date.now(),
      local_time: (timestamp, field) => {
        const date = new Date(timestamp);
        return [date.getFullYear(), date.getMonth() + 1, date.getDate(),
          date.getHours(), date.getMinutes(), date.getSeconds(), date.getDay()][field] ?? NaN;
      },
      convert_local_time: (year, month, day, hour, minute, second) => {
        const utc = new Date(0);
        utc.setUTCFullYear(year, month - 1, day);
        utc.setUTCHours(hour, minute, second, 0);
        const base = utc.getTime(), offsets = new Set(), matches = new Set();
        // Gather both sides of nearby DST/offset transitions, including
        // half-hour transitions. Never normalize a missing local time.
        for (let h = -48; h <= 48; h++) offsets.add(new Date(base + h * 3600000).getTimezoneOffset());
        for (const offset of offsets) {
          const candidate = base + offset * 60000, date = new Date(candidate);
          if (date.getFullYear() === year && date.getMonth() === month - 1 &&
              date.getDate() === day && date.getHours() === hour &&
              date.getMinutes() === minute && date.getSeconds() === second) matches.add(candidate);
        }
        return matches.size === 1 ? [...matches][0] : NaN;
      },
      schedule: guard((task, milliseconds) => {
        if (stopped) return 0;
        if (timers.has(task)) clearTimeout(timers.get(task));
        timers.set(task, setTimeout(() => {
          timers.delete(task);
          if (stopped) return;
          try {
            hostError = undefined;
            if (!instance.exports.bzvm_resume(task)) throw hostError || new Error(read(instance.exports.bzvm_error()));
            announceReady();
          } catch (error) { resumeError(error); }
        }, Math.ceil(milliseconds)));
        return 1;
      }, 0),
      read: guard((pathPointer, output, capacity, task, sitePointer) => {
        const path = read(pathPointer); let value;
        if(path.startsWith('JSON.file:') || path.startsWith('File.exists:')) {
          const exists=path.startsWith('File.exists:');
          const entry=jsonFile(path.slice(exists ? 12 : 10));
          if(exists && entry.status===404){const bytes=encoder.encode('dead');memory().set(bytes,output);memory()[output+bytes.length]=0;return bytes.length;}
          if(entry.error)throw entry.error;
          if(entry.source===null)return -2;
          const bytes=encoder.encode(exists ? 'alive' : entry.source);if(bytes.length>=capacity)throw new Error('JSON file exceeds buffer');
          memory().set(bytes,output);memory()[output+bytes.length]=0;return bytes.length;
        }
        if (path === 'Browser.platform') value = platform;
        else if (/^Browser\.pointer\.(xpos|ypos)$/.test(path)) value = pointer[path.split('.')[2]];
        else if (/^Browser\.input\.[A-Za-z_0-9]+\.(held|pressed|released)$/.test(path)) {
          const [, , name, state] = path.split('.'), key=keys.get(name.toLowerCase());
          value=false;
          if(key && state === 'held') value=key.held;
          else if(key) {
            const session=inputSessions.get(task), site=(sitePointer ? read(sitePointer) : path)+':'+path;
            if(session) {
              const seen=session.sites.get(site) ?? session.base.get(name.toLowerCase())?.[state] ?? 0;
              value=key[state]>seen;session.sites.set(site,value ? seen+1 : seen);
            }
          }
        } else {
          const {nodes, property, style, attribute, multiple}=resolve(path);
          const values=nodes.map(node => attribute ? node.getAttribute(attribute) : style ? node.style[style] : node[property]);
          value=multiple ? values.map(v=>String(v??'')) : values[0]??null;
        }
        const bytes = encoder.encode('\x1e'+JSON.stringify(value));
        if (bytes.length >= capacity) throw new Error("Browser value exceeds 64 KiB prototype limit");
        memory().set(bytes, output); memory()[output + bytes.length] = 0; return bytes.length;
      }, -1),
      write: guard((pathPointer, valuePointer) => {
        const {nodes, property, style, attribute} = resolve(read(pathPointer));
        const value = read(valuePointer);
        for(const node of nodes) if (style) {
          if (!(style in node.style)) throw new Error(`Unknown CSS property '${style}'`);
          node.style[style] = value;
        } else if(attribute) node.setAttribute(attribute,value); else node[property] = value;
        return 1;
      }, 0),
      bind: guard((idPointer, targetPointer) => {
        const id = read(idPointer), target = read(targetPointer), [selector, kind='clicked'] = id.split('|');
        const nodes = elements(selector), eventName={clicked:'click',changed:'change',inputted:'input',submitted:'submit'}[kind];
        if(!eventName)throw new Error('Unknown browser event');
        if (bindings.has(id)) bindings.get(id)();
        const callback = event => {
          if(kind==='submitted')event.preventDefault();
          let pointer;
          try {
            hostError = undefined; pointer = allocate(target);
            if (!instance.exports.bzvm_call(pointer)) throw hostError || new Error(read(instance.exports.bzvm_error()));
          } catch (error) { report(error); }
          finally { if (pointer) instance.exports.free(pointer); }
        };
        for(const node of nodes)node.addEventListener(eventName, callback);
        bindings.set(id, () => nodes.forEach(node=>node.removeEventListener(eventName, callback))); return 1;
      }, 0),
      raw: guard((kind, sourcePointer) => {
        const source = read(sourcePointer);
        if (kind === 1) new Function(source)();
        else { const style = document.createElement("style"); style.textContent = source; document.head.append(style); }
        return 1;
      }, 0),
      print: pointer => console.log(read(pointer))
    }, wasi_snapshot_preview1: {
      clock_time_get: (clock, precision, output) => {
        if (clock !== 0 && clock !== 1) return 28;
        const milliseconds = clock === 0 ? Date.now() : (globalThis.performance?.now?.() ?? Date.now());
        new DataView(instance.exports.memory.buffer).setBigUint64(output, BigInt(Math.floor(milliseconds * 1000000)), true);
        return 0;
      },
      args_sizes_get: (argc, size) => { const d = new DataView(instance.exports.memory.buffer); d.setUint32(argc,0,true); d.setUint32(size,0,true); return 0; },
      args_get: () => 0,
      environ_sizes_get: (count, size) => { const d = new DataView(instance.exports.memory.buffer); d.setUint32(count,0,true); d.setUint32(size,0,true); return 0; },
      environ_get: () => 0,
      fd_write: (fd, iovs, count, output) => {
        const d = new DataView(instance.exports.memory.buffer); let total=0, parts=[];
        for(let i=0;i<count;i++){const ptr=d.getUint32(iovs+i*8,true),len=d.getUint32(iovs+i*8+4,true);parts.push(decoder.decode(memory().subarray(ptr,ptr+len)));total+=len;}
        (fd===2?console.error:console.log)(parts.join("")); d.setUint32(output,total,true); return 0;
      },
      fd_close: () => 8, fd_seek: () => 8, fd_fdstat_get: () => 8,
      path_open: () => 76, fd_read: () => 76,
      proc_exit: code => {throw new Error(`bZVM exited (${code})`);},
      random_get: (ptr, len) => { crypto.getRandomValues(memory().subarray(ptr,ptr+len));return 0; }
    }};
    // Revalidate the paired binary so an updated loader cannot silently run an
    // older cached WASM module with a different export/API surface.
    const response = await fetch(wasmURL, {cache:'no-cache'});
    if (!response.ok) throw new Error(`bZVM download failed: HTTP ${response.status}`);
    const result = await WebAssembly.instantiate(await response.arrayBuffer(), imports);
    instance = result.instance;
    if (instance.exports._initialize) instance.exports._initialize();
    let settingsURL = new URL(loader?.dataset?.project || 'project.zsettings', document.baseURI || location.href);
    let settingsResponse;
    for (let level = 0; level < 32; level++) {
      if (settingsURL.origin !== new URL(location.href).origin) throw new Error("Project settings must be served from the page's own origin.");
      const response = await fetch(settingsURL);
      if (response.ok) { settingsResponse = response; break; }
      if (response.status !== 404 || loader?.dataset?.project) throw new Error(`Project settings download failed: HTTP ${response.status}`);
      const parent = new URL('../project.zsettings', settingsURL);
      if (parent.href === settingsURL.href) break;
      settingsURL = parent;
    }
    if (settingsResponse) {
      const settingsSource = await settingsResponse.text();
      if (encoder.encode(settingsSource).length > 1048576) throw new Error("Project settings exceed the 1 MiB prototype limit");
      const pointer = allocate(settingsSource);
      try {
        if (!instance.exports.bzvm_settings(pointer)) throw new Error(read(instance.exports.bzvm_error()));
        project = {id: read(instance.exports.bzvm_project_id()), name: read(instance.exports.bzvm_project_name()), root: new URL(".", settingsURL).href};
      } finally { instance.exports.free(pointer); }
    }
    instance.exports.bzvm_reset();
    // HTML tags select startup modules; imports select callable dependencies.
    // Queue every HTML entry first so imports cannot change startup order.
    const pending = [], entries = [], requested = new Map(), inlineModules = new Map();
    const sourceKey = value => {
      const url = new URL(value, document.baseURI || location.href);
      // Cache-busting tags and ordinary imports refer to the same source file.
      url.search = ''; url.hash = '';
      return url.href;
    };
    for (let index = 0; index < scripts.length; index++) {
      const script = scripts[index];
      const url = script.src ? new URL(script.src, document.baseURI || location.href).href : location.href;
      const key = script.src ? sourceKey(url) : null;
      if (key && requested.has(key)) continue;
      if (pending.length >= 64) throw new Error('Browser project exceeds the 64-file prototype limit');
      let source = script.textContent;
      let name = script.dataset?.name || (scripts.length === 1 ? 'Main' : 'Inline' + (index + 1));
      if (script.src) {
        const response = await fetch(url);
        if (!response.ok) throw new Error(`Z# script download failed: HTTP ${response.status} (${url})`);
        source = await response.text();
        name = new URL(url).pathname.split('/').pop().replace(/\.zsharp$/i, '');
      } else {
        if (!/^[A-Za-z_][A-Za-z_0-9]*$/.test(name)) throw new Error(`Invalid inline Z# filename '${name}'; data-name must be an identifier.`);
      }
      const module = {source, name, url};
      pending.push(module); entries.push(module);
      if (key) requested.set(key, module);
      else {
        if (inlineModules.has(name)) throw new Error(`Duplicate Z# filename '${name}'; use unique script filenames.`);
        inlineModules.set(name, module);
      }
    }
    const filenames = new Set();
    let totalBytes = 0;
    for (let index = 0; index < pending.length; index++) {
      const module = pending[index];
      if (filenames.has(module.name)) throw new Error(`Duplicate Z# filename '${module.name}'; use unique script filenames.`);
      filenames.add(module.name);
      totalBytes += encoder.encode(module.source).length;
      if (totalBytes > 8388608 || pending.length > 64) throw new Error('Browser project exceeds the 64-file / 8 MiB prototype limit');
      const sourcePointer = allocate(module.source), namePointer = allocate(module.name);
      let moduleIndex;
      try {
        moduleIndex = instance.exports.bzvm_load(sourcePointer,namePointer) - 1;
        if (moduleIndex < 0) throw new Error(read(instance.exports.bzvm_error()));
        module.index = moduleIndex;
      } finally { instance.exports.free(sourcePointer);instance.exports.free(namePointer); }
      exposeSource(module);
      for (let i = 0; i < instance.exports.bzvm_import_count(moduleIndex); i++) {
        const path = read(instance.exports.bzvm_import(moduleIndex,i));
        if (path === 'ZSharp.Application') throw new Error('ZSharp.Application requires a desktop app/game and is not supported in bZVM.');
        if (path === 'ZSharp.Multiplayer') throw new Error('ZSharp.Multiplayer requires a native ZVM and is not supported in bZVM.');
        if (['ZSharp.Speech','ZSharp.Microphone','ZSharp.Speaker','ZSharp.Desktop','ZSharp.Window','ZSharp.Hardware','ZSharp.Timer'].includes(path))
          throw new Error(`${path} is a desktop-only API and is not supported in bZVM.`);
        if (path === 'ZSharp.JavaScript' && typeof instance.exports.bzvm_js_settle !== 'function')
          throw new Error('JavaScript.call requires matching Gen 2 bzvm.js and bzvm.wasm files.');
        if (['ZSharp.Browser','ZSharp.JavaScript','ZSharp.HTTP','ZSharp.Websocket','ZSharp.JSON'].includes(path)) continue;
        if (!project) throw new Error('File imports require project.zsettings in the project root.');
        const parts = path.split('.');
        if (parts.shift() !== project.id) throw new Error(`Import '${path}' is not part of project '${project.id}'; external dependencies are not supported yet.`);
        if (!parts.length || parts.some(part => !/^[A-Za-z_][A-Za-z0-9_]*$/.test(part))) throw new Error(`Import '${path}' requires an explicit project-relative file path; wildcard imports are not supported yet.`);
        if (parts.length === 1 && inlineModules.has(parts[0])) continue;
        const url = new URL(parts.join('/') + '.zsharp',project.root);
        const key = sourceKey(url.href);
        if (requested.has(key)) continue;
        if (pending.length >= 64) throw new Error('Browser project exceeds the 64-file prototype limit');
        const response = await fetch(url);
        if (!response.ok) throw new Error(`Could not load import '${path}': HTTP ${response.status} (${url.pathname})`);
        const imported = {source: await response.text(), name: parts.at(-1), url: url.href};
        pending.push(imported); requested.set(key, imported);
      }
    }
    for(let module=0;module<pending.length;module++) {
      for(let index=0;;index++) {
        const path=read(instance.exports.bzvm_json_path(module,index));if(!path)break;
        const entry=jsonFile(path);await entry.promise;if(entry.error)throw entry.error;
      }
    }
    if (stopped) return;
    if (typeof instance.exports.bzvm_entry !== 'function')
      throw new Error('bZVM loader/binary version mismatch; update bzvm.js and bzvm.wasm together.');
    for (const entry of entries) {
      if (!instance.exports.bzvm_entry(entry.index)) throw new Error(read(instance.exports.bzvm_error()));
    }
    if (!instance.exports.bzvm_run()) throw hostError || new Error(read(instance.exports.bzvm_error()));
    announceReady();
  }
  const start = () => boot().catch(error => { dispose(); report(error); });
  if(document.readyState==="loading")document.addEventListener("DOMContentLoaded",start,{once:true});
  else start();
})();
