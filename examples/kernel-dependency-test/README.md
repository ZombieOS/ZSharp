# Kernel source dependencies

This example builds one standalone x86_64 kernel from a root project, an
arithmetic library, and that library's own common dependency. Each library is
an ordinary source project with its own `project.zsettings`. Only the root
project has a `Kernel.zkern`.

The versioned folders under `Dependencies` are matching local copies, so
building this example needs no Store download. They can be independent
repositories copied into those folders. When a declared version is absent,
the builder downloads that exact source `.zpackage` release from the Store.

```bash
zsharp package iso examples/kernel-dependency-test dependency-test.iso
qemu-system-x86_64 -cdrom dependency-test.iso -m 128M -serial stdio
```

The kernel prints `ZSHARP_KERNEL_DEPENDENCIES_OK` when it has called into
`mathlib`, followed a relative call within that library, and called its
`common` dependency. Root and library sources deliberately share module names
to check that their namespaces remain separate. Library `Start` functions do
not run automatically.

See the [kernel guide](../../docs/KERNEL.md) for the supported freestanding language and dependency rules.
