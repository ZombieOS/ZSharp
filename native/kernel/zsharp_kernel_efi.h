#ifndef ZSHARP_KERNEL_EFI_H
#define ZSHARP_KERNEL_EFI_H

/* Forced include for the single generated UEFI translation unit. Firmware
 * owns the console and memory map. No Limine requests or kernel startup. */
#include "zsharp_kernel_runtime.h"
#include "zsharp_kernel_memory.h"

typedef uintptr_t (__attribute__((ms_abi)) *zk_efi_entry_fn)(uintptr_t, uintptr_t);
extern uintptr_t __attribute__((ms_abi)) efi_main(uintptr_t image, uintptr_t system);
_Static_assert(sizeof(uintptr_t) == 8 && sizeof(wchar_t) == 2,
               "UEFI requires x86_64 pointers and 16-bit firmware characters");

/* Keep a real DIR64 relocation even for apps containing only RIP-relative
 * references so firmware can load the image away from its preferred base. */
zk_efi_entry_fn const zk_efi_entry = efi_main;

_Noreturn void zk_trap(const char *reason) {
    (void)reason;
    __builtin_trap();
}

#endif
