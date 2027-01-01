#ifndef ZSHARP_KERNEL_ASSETS_H
#define ZSHARP_KERNEL_ASSETS_H

/* Runtime implementation, included once by kernel_runtime.c. Limine keeps
 * the original file, including trailers outside the ELF load segments. */
#include "zsharp_kernel_runtime.h"
#include <limine.h>

__attribute__((used, section(".limine_requests")))
volatile struct limine_executable_file_request zk_asset_file_request = {
    .id = LIMINE_EXECUTABLE_FILE_REQUEST_ID, .revision = 0,
};

static const struct limine_file *zk_retained_file(void) {
    const struct limine_executable_file_response *response = zk_asset_file_request.response;
    const struct limine_file *file = response ? response->executable_file : NULL;
    /* Require a representable one-past address even for an empty tail. */
    if (!file || !file->address || !file->size ||
        file->size > UINTPTR_MAX - (uintptr_t)file->address) return NULL;
    return file;
}

uintptr_t zk_asset_file_size(void) {
    const struct limine_file *file = zk_retained_file();
    return file ? (uintptr_t)file->size : 0;
}

/* Borrowed read-only bytes. Callers must keep the boot mapping alive. */
uintptr_t zk_asset_file_slice(uintptr_t offset, uintptr_t length) {
    const struct limine_file *file = zk_retained_file();
    if (!file || offset > file->size || length > file->size - offset) return 0;
    return (uintptr_t)file->address + offset;
}

uint8_t zk_asset_file_read8(uintptr_t offset) {
    const uintptr_t address = zk_asset_file_slice(offset, 1);
    if (!address) zk_trap("kernel file byte out of bounds");
    return *(const uint8_t *)address;
}

#endif
