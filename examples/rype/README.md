# Call RYPE from Z#

[Main.zsharp](Main.zsharp) imports `ryp:rype_example.Rype.Utilities` and calls three public functions from [lib.ryp](Rype/src/lib.ryp). The import starts with the project ID from [project.zsettings](project.zsettings). Calls inside that project can use the shorter `ryp:Rype.Utilities:Add` form.

## Try it on Windows

In PowerShell, open this example folder with RYPE and a Gen 2 build of Z# on your path.

```powershell
rype compile Rype --lib --name Utilities
Copy-Item Rype/target/release/Utilities.dll Rype/Utilities.zryp.dll
zsharp run Main.zsharp
```

Expected output

```text
42
Hello, Z#!
Cannot divide by zero
```

`Divide` returns RYPE’s `NILE` on division by zero. The script checks the result against Z#’s `null`.

## Build for another desktop

Use the target that matches your ZVM’s OS and CPU. For example, to prepare a library for Linux x86-64 from Windows, run

```powershell
rype compile Rype --lib --name Utilities --target linux-x86_64
Copy-Item Rype/target/linux-x86_64/release/Utilities.so Rype/Utilities.zryp.so
```

For an Apple Silicon Mac, use `--target macos-arm64` and copy `Rype/target/macos-arm64/release/Utilities.dylib` to `Rype/Utilities.zryp.dylib`. Transfer the example folder to the target machine and run `zsharp run Main.zsharp` there.

Rebuild and copy the library after editing the RYPE source. The ZVM loads the compiled library directly. Only the build machine needs the RYPE compiler.
