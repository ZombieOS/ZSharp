#ifndef ZSHARP_KERNEL_RUNTIME_H
#define ZSHARP_KERNEL_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if !defined(__x86_64__)
#error "Z# kernels currently target freestanding x86_64"
#endif

void zk_serial_write(const char *text);
void zk_serial_number(uint64_t value);
void zk_console_write(const char *text);
void zk_console_number(uint64_t value);
void zk_graphics_clear(uint32_t rgb);
void zk_graphics_rectangle(uintptr_t x, uintptr_t y, uintptr_t width, uintptr_t height, uint32_t rgb);
void zk_graphics_circle(uintptr_t x, uintptr_t y, uintptr_t radius, uint32_t rgb);
void zk_graphics_text(uintptr_t x, uintptr_t y, const char *text, uint32_t rgb, uintptr_t scale);
void zk_graphics_number(uintptr_t x, uintptr_t y, uint64_t value, uint32_t rgb, uintptr_t scale);
bool zk_input_key_down(uint16_t set1_scan_code);
void zk_time_sleep_ms(uint32_t milliseconds);
uint8_t zk_io_read8(uint16_t port);
uint16_t zk_io_read16(uint16_t port);
uint32_t zk_io_read32(uint16_t port);
void zk_io_write8(uint16_t port, uint8_t value);
void zk_io_write16(uint16_t port, uint16_t value);
void zk_io_write32(uint16_t port, uint32_t value);
uint8_t zk_memory_read8(uintptr_t address);
uint16_t zk_memory_read16(uintptr_t address);
uint32_t zk_memory_read32(uintptr_t address);
uint64_t zk_memory_read64(uintptr_t address);
void zk_memory_write8(uintptr_t address, uint8_t value);
void zk_memory_write16(uintptr_t address, uint16_t value);
void zk_memory_write32(uintptr_t address, uint32_t value);
void zk_memory_write64(uintptr_t address, uint64_t value);
/* RAM supports unaligned fields. MMIO requires a naturally aligned register. */
uint8_t zk_ram_read8(uintptr_t address);
uint16_t zk_ram_read16(uintptr_t address);
uint32_t zk_ram_read32(uintptr_t address);
uint64_t zk_ram_read64(uintptr_t address);
void zk_ram_write8(uintptr_t address, uint8_t value);
void zk_ram_write16(uintptr_t address, uint16_t value);
void zk_ram_write32(uintptr_t address, uint32_t value);
void zk_ram_write64(uintptr_t address, uint64_t value);
uint8_t zk_mmio_read8(uintptr_t address);
uint16_t zk_mmio_read16(uintptr_t address);
uint32_t zk_mmio_read32(uintptr_t address);
uint64_t zk_mmio_read64(uintptr_t address);
void zk_mmio_write8(uintptr_t address, uint8_t value);
void zk_mmio_write16(uintptr_t address, uint16_t value);
void zk_mmio_write32(uintptr_t address, uint32_t value);
void zk_mmio_write64(uintptr_t address, uint64_t value);
void zk_dma_read_barrier(void);
void zk_dma_write_barrier(void);
void zk_dma_barrier(void);
extern volatile struct limine_executable_file_request zk_asset_file_request;
uintptr_t zk_asset_file_size(void);
uintptr_t zk_asset_file_slice(uintptr_t offset, uintptr_t length);
uint8_t zk_asset_file_read8(uintptr_t offset);
uintptr_t zk_boot_direct_map_offset(void);
uintptr_t zk_boot_memory_map_count(void);
uint64_t zk_boot_memory_map_base(uintptr_t index);
uint64_t zk_boot_memory_map_length(uintptr_t index);
uint64_t zk_boot_memory_map_type(uintptr_t index);
uintptr_t zk_boot_framebuffer_address(void);
uintptr_t zk_boot_framebuffer_width(void);
uintptr_t zk_boot_framebuffer_height(void);
uintptr_t zk_boot_framebuffer_pitch(void);
/* Raw boot outputs. Missing slots and out-of-range indices return zero. */
uintptr_t zk_boot_output_count(void);
uintptr_t zk_boot_output_address(uintptr_t index);
uintptr_t zk_boot_output_width(uintptr_t index);
uintptr_t zk_boot_output_height(uintptr_t index);
uintptr_t zk_boot_output_pitch(uintptr_t index);
uint16_t zk_boot_output_bpp(uintptr_t index);
uint8_t zk_boot_output_model(uintptr_t index);
uint8_t zk_boot_output_red_size(uintptr_t index);
uint8_t zk_boot_output_red_shift(uintptr_t index);
uint8_t zk_boot_output_green_size(uintptr_t index);
uint8_t zk_boot_output_green_shift(uintptr_t index);
uint8_t zk_boot_output_blue_size(uintptr_t index);
uint8_t zk_boot_output_blue_shift(uintptr_t index);
uintptr_t zk_boot_output_edid_address(uintptr_t index);
uintptr_t zk_boot_output_edid_size(uintptr_t index);
/* Firmware entry points are physical addresses, zero when absent. */
uintptr_t zk_boot_rsdp_address(void);
uintptr_t zk_boot_smbios32_address(void);
uintptr_t zk_boot_smbios64_address(void);
_Noreturn void zk_cpu_halt(void);
void zk_cpu_pause(void);
_Noreturn void zk_test_exit(uint32_t code);
_Noreturn void zk_trap(const char *reason);

#endif
