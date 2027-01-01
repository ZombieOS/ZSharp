#ifndef ZSHARP_KERNEL_MEMORY_H
#define ZSHARP_KERNEL_MEMORY_H

#include "zsharp_kernel_runtime.h"

#define MEMORY_ACCESS(BITS, TYPE) \
    TYPE zk_memory_read##BITS(uintptr_t address) { \
        return *(volatile TYPE *)address; \
    } \
    void zk_memory_write##BITS(uintptr_t address, TYPE value) { \
        *(volatile TYPE *)address = value; \
    }
MEMORY_ACCESS(8, uint8_t)
MEMORY_ACCESS(16, uint16_t)
MEMORY_ACCESS(32, uint32_t)
MEMORY_ACCESS(64, uint64_t)
#undef MEMORY_ACCESS

/* Copy the scalar's representation so packed fields in ordinary RAM need
 * neither alignment nor a matching effective type. MMIO must issue exactly
 * one aligned volatile transfer of the requested width. */
#define RAM_AND_MMIO(BITS, TYPE) \
    TYPE zk_ram_read##BITS(uintptr_t address) { \
        TYPE value; \
        __builtin_memcpy(&value, (const void *)address, sizeof(value)); \
        return value; \
    } \
    void zk_ram_write##BITS(uintptr_t address, TYPE value) { \
        __builtin_memcpy((void *)address, &value, sizeof(value)); \
    } \
    TYPE zk_mmio_read##BITS(uintptr_t address) { \
        if (address % sizeof(TYPE)) zk_trap("unaligned MMIO read"); \
        __asm__ volatile("" ::: "memory"); \
        TYPE value = *(volatile TYPE *)address; \
        __asm__ volatile("" ::: "memory"); \
        return value; \
    } \
    void zk_mmio_write##BITS(uintptr_t address, TYPE value) { \
        if (address % sizeof(TYPE)) zk_trap("unaligned MMIO write"); \
        __asm__ volatile("" ::: "memory"); \
        *(volatile TYPE *)address = value; \
        __asm__ volatile("" ::: "memory"); \
    }
RAM_AND_MMIO(8, uint8_t)
RAM_AND_MMIO(16, uint16_t)
RAM_AND_MMIO(32, uint32_t)
RAM_AND_MMIO(64, uint64_t)
#undef RAM_AND_MMIO

/* Ordering for coherent x86_64 DMA. These do not map memory, flush caches
 * for non-coherent hardware or wait for device completion. */
void zk_dma_read_barrier(void) { __asm__ volatile("lfence" ::: "memory"); }
void zk_dma_write_barrier(void) { __asm__ volatile("sfence" ::: "memory"); }
void zk_dma_barrier(void) { __asm__ volatile("mfence" ::: "memory"); }

#endif
