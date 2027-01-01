# Browser tests

Run these commands from the repository root with Node.js 24. They use the
loader and WebAssembly in [browser/dist](../dist/). The network test also
loads [the source loader](../bzvm.js) against a local server. Use the
Generation 2 build with `ZSHARP_EXPECT_GEN2=1` for the full suite.
The native `zsharp_syntax_regressions` test also compiles the
[greeting example](../example/async/) and checks the bytecode version.

```sh
node browser/tests/tests.mjs
node browser/tests/declaration-tests.mjs
node browser/tests/json-tests.mjs
node browser/tests/loader-tests.mjs
node browser/tests/multi-entry-tests.mjs
node browser/tests/javascript-tests.mjs
```

The following tests compare browser behavior with a native ZVM. Set
`ZSHARP_NATIVE` to the absolute path of your executable if it differs
from `build/Release/zsharp.exe`.

```sh
node browser/tests/tests.mjs --native
node browser/tests/time-tests.mjs
node browser/tests/network-tests.mjs
```

Set `ZSHARP_BROWSER_ONLY=1` to run just the browser half of the network test.
[Browser fixtures](fixtures/) live here. The [JSON document test](../../tests/fixtures/syntax/JsonDocument.zsharp)
is shared with the native suite.
