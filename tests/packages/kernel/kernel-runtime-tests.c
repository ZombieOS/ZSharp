/* The production renderer/parser/timer run unchanged; only hardware entrypoints
 * are stubbed. No privileged instructions or host devices are accessed. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define ZSHARP_KERNEL_TEST 1
#define ZSHARP_KERNEL_IO_POLL_LIMIT 64u
#define ZSHARP_KERNEL_TIMER_POLL_LIMIT 4096u
#include "../../../native/kernel/kernel_runtime.c"

static unsigned checks;
#define CHECK(condition) do { ++checks; if (!(condition)) { \
    fprintf(stderr, "runtime check failed at line %d: %s\n", __LINE__, #condition); exit(1); } } while (0)

struct input_byte { uint8_t value, flags; };
static struct input_byte input_queue[2048];
static unsigned input_head, input_tail, status_reads, data_reads;
static bool no_controller, busy_controller, no_ack;
static unsigned resend_f0, f0_writes, f5_writes, command_writes;
static uint8_t controller_config, pending_config, speaker;
static bool timer_running, timer_out, timer_never_completes, timer_inject_key;
static unsigned timer_reads, timer_complete_after, timer_phase, timer_count;
static uint16_t timer_low, timer_counts[16];
static unsigned pause_count, speaker_during_timer;
static jmp_buf trap_jump;
static bool trap_expected;
static const char *trapped;

static void enqueue(uint8_t value, uint8_t flags) {
    CHECK(input_tail < sizeof(input_queue) / sizeof(*input_queue));
    input_queue[input_tail++] = (struct input_byte){value, flags};
}

uint8_t zk_io_read8(uint16_t port) {
    if (port == 0x64) {
        ++status_reads;
        if (no_controller) return 0xff;
        if (busy_controller) return 2;
        return input_head < input_tail ? (uint8_t)(1 | input_queue[input_head].flags) : 0;
    }
    if (port == 0x60) {
        ++data_reads;
        CHECK(input_head < input_tail);
        return input_queue[input_head++].value;
    }
    if (port == 0x61) {
        if (timer_running) {
            ++timer_reads;
            if (timer_inject_key && timer_reads == 2) { enqueue(0xe0, 0); enqueue(0x4b, 0); }
            if (!timer_never_completes && timer_reads >= timer_complete_after) timer_out = true;
        }
        return (uint8_t)((speaker & ~0x20u) | (timer_out ? 0x20u : 0));
    }
    if (port == 0x3fd) return 0x20;
    return 0;
}
uint16_t zk_io_read16(uint16_t port) { return zk_io_read8(port); }
uint32_t zk_io_read32(uint16_t port) { return zk_io_read8(port); }
void zk_io_write8(uint16_t port, uint8_t value) {
    if (port == 0x64) {
        ++command_writes;
        if (value == 0xad) controller_config |= 0x10;
        if (value == 0xae) controller_config &= (uint8_t)~0x10u;
        if (value == 0x20) enqueue(controller_config, 0);
        if (value == 0x60) pending_config = 1;
    } else if (port == 0x60) {
        if (pending_config) { controller_config = value; pending_config = 0; return; }
        if (value == 0xf0) ++f0_writes;
        if (value == 0xf5) ++f5_writes;
        if (!no_ack) {
            if (value == 0xf0 && resend_f0) { --resend_f0; enqueue(0xfe, 0); }
            else enqueue(0xfa, 0);
        }
    } else if (port == 0x43) {
        CHECK(value == 0xb0);
        timer_phase = 0;
        timer_out = false;
        timer_running = false;
    } else if (port == 0x42) {
        if (!timer_phase) { timer_low = value; timer_phase = 1; }
        else {
            CHECK(timer_count < sizeof(timer_counts) / sizeof(*timer_counts));
            timer_counts[timer_count++] = (uint16_t)(timer_low | (uint16_t)value << 8);
            timer_phase = 0;
        }
    } else if (port == 0x61) {
        speaker = value;
        if (!(value & 1)) timer_running = false;
        else if (!timer_out) { timer_running = true; timer_reads = 0; if (value & 2) ++speaker_during_timer; }
    }
}
void zk_io_write16(uint16_t port, uint16_t value) { zk_io_write8(port, (uint8_t)value); }
void zk_io_write32(uint16_t port, uint32_t value) { zk_io_write8(port, (uint8_t)value); }
void zk_cpu_pause(void) { ++pause_count; }
_Noreturn void zk_cpu_halt(void) { fprintf(stderr, "unexpected halt\n"); exit(1); }
_Noreturn void zk_test_exit(uint32_t code) { fprintf(stderr, "unexpected debug exit %u\n", code); exit(1); }
_Noreturn void zk_trap(const char *reason) {
    trapped = reason;
    if (trap_expected) longjmp(trap_jump, 1);
    fprintf(stderr, "unexpected trap: %s\n", reason); exit(1);
}

static void reset_hardware(void) {
    input_head = input_tail = status_reads = data_reads = 0;
    no_controller = busy_controller = no_ack = false;
    resend_f0 = f0_writes = f5_writes = command_writes = 0;
    controller_config = 0x37; pending_config = 0;
    keyboard_initialized = keyboard_available = false;
    keyboard_clear();
    speaker = 2; timer_running = false; timer_out = true;
    timer_never_completes = timer_inject_key = false;
    timer_reads = timer_phase = timer_count = pause_count = speaker_during_timer = 0;
    timer_complete_after = 5; trapped = NULL; trap_expected = false;
}

#define FB_STRIDE 132u
#define FB_ROWS 80u
#define SENTINEL 0x5a6b7c8du
static uint32_t framebuffer_memory[FB_STRIDE * FB_ROWS + 4];
static struct limine_framebuffer framebuffer;

static void framebuffer_setup(uintptr_t width, uintptr_t height, uintptr_t stride) {
    for (unsigned index = 0; index < sizeof(framebuffer_memory) / sizeof(*framebuffer_memory); ++index)
        framebuffer_memory[index] = SENTINEL;
    framebuffer = (struct limine_framebuffer){
        .address = &framebuffer_memory[2], .width = width, .height = height,
        .pitch = stride * 4, .bpp = 32, .memory_model = LIMINE_FRAMEBUFFER_RGB,
        .red_mask_size = 8, .red_mask_shift = 16, .green_mask_size = 8,
        .green_mask_shift = 8, .blue_mask_size = 8, .blue_mask_shift = 0,
    };
    CHECK(framebuffer_initialize(&framebuffer));
}
static uint32_t pixel(uintptr_t x, uintptr_t y) {
    return framebuffer_memory[2 + y * (framebuffer.pitch / 4) + x];
}
static void framebuffer_guards(void) {
    CHECK(framebuffer_memory[0] == SENTINEL && framebuffer_memory[1] == SENTINEL);
    for (uintptr_t row = 0; row < framebuffer.height; ++row)
        for (uintptr_t x = framebuffer.width; x < framebuffer.pitch / 4; ++x) CHECK(pixel(x, row) == SENTINEL);
    for (uintptr_t index = 2 + framebuffer.height * (framebuffer.pitch / 4);
         index < sizeof(framebuffer_memory) / sizeof(*framebuffer_memory); ++index) CHECK(framebuffer_memory[index] == SENTINEL);
}
static void expect_fill(uint32_t value) {
    for (uintptr_t row = 0; row < framebuffer.height; ++row)
        for (uintptr_t x = 0; x < framebuffer.width; ++x) CHECK(pixel(x, row) == value);
    framebuffer_guards();
}

static void test_graphics(void) {
    framebuffer_setup(7, 5, 9);
    zk_graphics_clear(0xff123456); expect_fill(0x123456);
    zk_graphics_rectangle(5, 4, UINTPTR_MAX, UINTPTR_MAX, 0xff00cc);
    for (unsigned row = 0; row < 5; ++row)
        for (unsigned x = 0; x < 7; ++x) CHECK(pixel(x, row) == (row == 4 && x >= 5 ? 0xff00cc : 0x123456));
    framebuffer_guards();
    zk_graphics_clear(0);
    zk_graphics_rectangle(UINTPTR_MAX, 0, 10, 10, 1);
    zk_graphics_rectangle(0, UINTPTR_MAX, 10, 10, 1);
    zk_graphics_rectangle(0, 0, 0, UINTPTR_MAX, 1);
    zk_graphics_rectangle(0, 0, UINTPTR_MAX, 0, 1); expect_fill(0);
    for (unsigned radius = 0; radius < 5; ++radius) {
        zk_graphics_clear(0);
        zk_graphics_circle(1, 2, radius, 0xffffff);
        for (unsigned row = 0; row < 5; ++row)
            for (unsigned x = 0; x < 7; ++x) {
                int dx = (int)x - 1, dy = (int)row - 2;
                CHECK(pixel(x, row) == (dx * dx + dy * dy <= (int)(radius * radius) ? 0xffffff : 0));
            }
        framebuffer_guards();
    }
    zk_graphics_clear(0); zk_graphics_circle(UINTPTR_MAX, UINTPTR_MAX, UINTPTR_MAX, 1); expect_fill(0);
    zk_graphics_circle(0, 0, UINTPTR_MAX, 0x010203); expect_fill(0x010203);
    zk_graphics_clear(0); zk_graphics_circle(UINTPTR_MAX, 0, UINTPTR_MAX, 1);
    for (unsigned row = 0; row < 5; ++row)
        for (unsigned x = 0; x < 7; ++x) CHECK(pixel(x, row) == (x || !row ? 1u : 0u));
    framebuffer_guards();

    framebuffer_setup(16, 16, 18); zk_graphics_clear(0);
    zk_graphics_text(1, 1, "X", 0xffffff, 2);
    const unsigned x_rows[7] = {17, 17, 10, 4, 10, 17, 17};
    for (unsigned row = 0; row < 16; ++row)
        for (unsigned x = 0; x < 16; ++x) {
            bool ink = row >= 1 && row < 15 && x >= 1 && x < 11 &&
                       (x_rows[(row - 1) / 2] & (1u << (4 - (x - 1) / 2)));
            CHECK(pixel(x, row) == (ink ? 0xffffffu : 0u));
        }
    framebuffer_guards();
    zk_graphics_clear(0); zk_graphics_text(1, 1, "X\nX", 0xabcdef, UINTPTR_MAX);
    for (unsigned row = 0; row < 16; ++row)
        for (unsigned x = 0; x < 16; ++x) CHECK(pixel(x, row) == (row && x ? 0xabcdefu : 0u));
    framebuffer_guards();
    zk_graphics_clear(0);
    zk_graphics_text(0, 0, NULL, 1, 2); zk_graphics_text(0, 0, "X", 1, 0);
    zk_graphics_text(UINTPTR_MAX, UINTPTR_MAX, "X", 1, UINTPTR_MAX); expect_fill(0);
    framebuffer_setup(128, 8, 132); zk_graphics_clear(0);
    zk_graphics_number(0, 0, UINT64_MAX, 0xffffff, 1);
    uint32_t saved[132 * 8]; memcpy(saved, &framebuffer_memory[2], sizeof(saved));
    zk_graphics_clear(0); zk_graphics_text(0, 0, "18446744073709551615", 0xffffff, 1);
    CHECK(!memcmp(saved, &framebuffer_memory[2], sizeof(saved))); framebuffer_guards();

    framebuffer_setup(3, 2, 5);
    framebuffer.red_mask_size = 5; framebuffer.red_mask_shift = 11;
    framebuffer.green_mask_size = 6; framebuffer.green_mask_shift = 5;
    framebuffer.blue_mask_size = 5; framebuffer.blue_mask_shift = 0;
    CHECK(framebuffer_initialize(&framebuffer)); zk_graphics_clear(0xff8000); expect_fill(0xfbe0);
    framebuffer.red_mask_size = framebuffer.green_mask_size = framebuffer.blue_mask_size = 8;
    framebuffer.red_mask_shift = 0; framebuffer.green_mask_shift = 8; framebuffer.blue_mask_shift = 16;
    CHECK(framebuffer_initialize(&framebuffer)); zk_graphics_clear(0x123456); expect_fill(0x563412);
    console_character('A'); console_character('\n'); framebuffer_guards();

    for (unsigned invalid = 0; invalid < 10; ++invalid) {
        struct limine_framebuffer bad = framebuffer;
        if (invalid == 0) bad.width = 0;
        if (invalid == 1) bad.width = 16385;
        if (invalid == 2) bad.height = 16385;
        if (invalid == 3) bad.pitch = 3;
        if (invalid == 4) bad.address = (void *)((uintptr_t)bad.address + 1);
        if (invalid == 5) bad.red_mask_size = 0;
        if (invalid == 6) bad.red_mask_size = 9;
        if (invalid == 7) bad.red_mask_shift = 31;
        if (invalid == 8) bad.red_mask_shift = bad.green_mask_shift;
        if (invalid == 9) bad.address = (void *)(UINTPTR_MAX - 3);
        CHECK(!framebuffer_initialize(&bad)); CHECK(!screen);
    }
    zk_graphics_clear(1); zk_graphics_rectangle(0, 0, 3, 3, 1);
    zk_graphics_circle(0, 0, 3, 1); zk_graphics_text(0, 0, "X", 1, 1);
}

static void test_keyboard(void) {
    reset_hardware(); CHECK(!zk_input_key_down(0)); CHECK(keyboard_available);
    CHECK(controller_config == 0x64); CHECK(f0_writes == 1 && f5_writes == 1);
    const unsigned codes[] = {0x11, 0x1e, 0x1f, 0x20, 0x39, 0x1c, 0x13, 0x01};
    for (unsigned i = 0; i < sizeof(codes) / sizeof(*codes); ++i) {
        enqueue((uint8_t)codes[i], 0); CHECK(zk_input_key_down((uint16_t)codes[i]));
        CHECK(zk_input_key_down((uint16_t)codes[i]));
        enqueue((uint8_t)(codes[i] | 0x80), 0); CHECK(!zk_input_key_down((uint16_t)codes[i]));
    }
    enqueue(0xe0, 0); CHECK(!zk_input_key_down(0x4b));
    enqueue(0x4b, 0); CHECK(zk_input_key_down(0x4b));
    enqueue(0x4b, 0); enqueue(0xcb, 0); CHECK(zk_input_key_down(0x4b)); /* release keypad, not held E0 arrow */
    enqueue(0xe0, 0); enqueue(0xcb, 0); CHECK(!zk_input_key_down(0x4b));
    enqueue(0xe0, 0); enqueue(0x99, 0x20); enqueue(0x4d, 0); CHECK(zk_input_key_down(0x4d));
    enqueue(0xe0, 0); enqueue(0x48, 0); CHECK(zk_input_key_down(0x48));
    enqueue(0x20, 0x80); CHECK(!zk_input_key_down(0x4d) && !zk_input_key_down(0x48));
    const uint8_t pause[] = {0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5};
    for (unsigned i = 0; i < sizeof(pause); ++i) enqueue(pause[i], 0);
    CHECK(!zk_input_key_down(0x1d) && !zk_input_key_down(0x45));
    enqueue(0x2a, 0); CHECK(zk_input_key_down(0x2a));
    enqueue(0xe0, 0); enqueue(0x2a, 0); enqueue(0xe0, 0); enqueue(0x37, 0);
    enqueue(0xe0, 0); enqueue(0xb7, 0); enqueue(0xe0, 0); enqueue(0xaa, 0);
    CHECK(zk_input_key_down(0x2a)); CHECK(!zk_input_key_down(0x37));
    enqueue(0xaa, 0); CHECK(!zk_input_key_down(0x2a));
    CHECK(!zk_input_key_down(0xffff));
    for (unsigned i = 0; i < 600; ++i) enqueue(0x1e, 0);
    unsigned before = data_reads; CHECK(zk_input_key_down(0x1e)); CHECK(data_reads - before == 256);
    CHECK(zk_input_key_down(0x1e)); CHECK(data_reads - before == 512);
    CHECK(zk_input_key_down(0x1e)); CHECK(data_reads - before == 600);
    no_controller = true; CHECK(!zk_input_key_down(0x1e)); CHECK(!keyboard_available);

    reset_hardware(); resend_f0 = 1; CHECK(!zk_input_key_down(0)); CHECK(keyboard_available && f0_writes == 2);
    reset_hardware(); no_ack = true; CHECK(!zk_input_key_down(0x1e));
    CHECK(!keyboard_available && !(controller_config & 0x10));
    CHECK(status_reads < 1000);
    reset_hardware(); busy_controller = true; CHECK(!zk_input_key_down(0x1e));
    CHECK(status_reads == ZSHARP_KERNEL_IO_POLL_LIMIT && command_writes == 0);
    reset_hardware(); no_controller = true; CHECK(!zk_input_key_down(0x1e)); CHECK(status_reads == 1);
}

static void test_timer(void) {
    reset_hardware(); zk_time_sleep_ms(0); CHECK(timer_count == 0 && keyboard_available);
    enqueue(0x39, 0); zk_time_sleep_ms(0); CHECK(zk_input_key_down(0x39));
    reset_hardware(); zk_time_sleep_ms(16); CHECK(timer_count == 1 && timer_counts[0] == 19091);
    CHECK(timer_reads >= timer_complete_after && pause_count >= timer_complete_after - 1);
    CHECK((speaker & 3) == 2 && !speaker_during_timer);
    reset_hardware(); zk_time_sleep_ms(120);
    CHECK(timer_count == 3 && timer_counts[0] == 59660 && timer_counts[1] == 59660 && timer_counts[2] == 23864);
    CHECK((speaker & 3) == 2 && !speaker_during_timer);
    reset_hardware(); timer_complete_after = 300; timer_inject_key = true; zk_time_sleep_ms(16);
    CHECK(zk_input_key_down(0x4b));
    reset_hardware(); no_controller = true; zk_time_sleep_ms(1); CHECK(timer_count == 1 && timer_counts[0] == 1194);
    reset_hardware(); timer_never_completes = true; trap_expected = true;
    if (!setjmp(trap_jump)) { zk_time_sleep_ms(UINT32_MAX); CHECK(false); }
    CHECK(trapped && strstr(trapped, "PIT channel 2"));
    CHECK(timer_count == 1 && timer_counts[0] == 59660);
    CHECK((speaker & 3) == 2 && timer_reads == ZSHARP_KERNEL_TIMER_POLL_LIMIT);
}

static void test_boot_outputs(void) {
    framebuffer_setup(64, 32, FB_STRIDE);
    CHECK(!zk_boot_output_count() && !zk_boot_output_address(0));
    uint8_t edid[128] = {0};
    struct limine_framebuffer second = {
        .address = &framebuffer_memory[1], .width = 91, .height = 37, .pitch = 192,
        .bpp = 16, .memory_model = LIMINE_FRAMEBUFFER_RGB,
        .red_mask_size = 5, .red_mask_shift = 11, .green_mask_size = 6,
        .green_mask_shift = 5, .blue_mask_size = 5, .blue_mask_shift = 0,
        .edid = edid, .edid_size = sizeof(edid),
    };
    struct limine_framebuffer *outputs[] = {&framebuffer, &second, NULL};
    struct limine_framebuffer_response reply = {.framebuffer_count = 3};
    framebuffer_request.response = &reply;
    CHECK(!zk_boot_output_count() && !zk_boot_output_pitch(0));
    reply.framebuffers = outputs;
    CHECK(zk_boot_output_count() == 3);
    CHECK(zk_boot_output_address(0) == (uintptr_t)framebuffer.address);
    CHECK(!zk_boot_output_edid_address(0) && !zk_boot_output_edid_size(0));
    /* The renderer accepts only 32 bpp, but raw outputs include RGB565. */
    CHECK(zk_boot_output_address(1) == (uintptr_t)second.address);
    CHECK(zk_boot_output_width(1) == 91 && zk_boot_output_height(1) == 37);
    CHECK(zk_boot_output_pitch(1) == 192 && zk_boot_output_bpp(1) == 16);
    CHECK(zk_boot_output_model(1) == LIMINE_FRAMEBUFFER_RGB);
    CHECK(zk_boot_output_red_size(1) == 5 && zk_boot_output_red_shift(1) == 11);
    CHECK(zk_boot_output_green_size(1) == 6 && zk_boot_output_green_shift(1) == 5);
    CHECK(zk_boot_output_blue_size(1) == 5 && zk_boot_output_blue_shift(1) == 0);
    CHECK(zk_boot_output_edid_address(1) == (uintptr_t)edid && zk_boot_output_edid_size(1) == 128);
    CHECK(!zk_boot_output_width(2) && !zk_boot_output_edid_size(2));
    CHECK(!zk_boot_output_bpp(3) && !zk_boot_output_address(UINTPTR_MAX));
    CHECK(zk_boot_framebuffer_address() == (uintptr_t)framebuffer.address);
    CHECK(zk_boot_framebuffer_width() == 64 && zk_boot_framebuffer_height() == 32);
    CHECK(zk_boot_framebuffer_pitch() == FB_STRIDE * 4);
    reply.framebuffer_count = UINT64_MAX;
    CHECK(!zk_boot_output_count() && !zk_boot_output_width(0));
    framebuffer_request.response = NULL;
}

static void test_boot_firmware(void) {
    CHECK(!zk_boot_rsdp_address() && !zk_boot_smbios32_address() && !zk_boot_smbios64_address());
    struct limine_rsdp_response acpi = {0};
    struct limine_smbios_response tables = {0};
    rsdp_request.response = &acpi;
    smbios_request.response = &tables;
    CHECK(!zk_boot_rsdp_address() && !zk_boot_smbios32_address() && !zk_boot_smbios64_address());
    acpi.address = (void *)(uintptr_t)0xef120;
    tables.entry_64 = (void *)(uintptr_t)UINT64_C(0x12345678000);
    CHECK(zk_boot_rsdp_address() == 0xef120);
    CHECK(!zk_boot_smbios32_address() && zk_boot_smbios64_address() == UINT64_C(0x12345678000));
    tables.entry_32 = (void *)(uintptr_t)0xf0100;
    CHECK(zk_boot_smbios32_address() == 0xf0100);
    rsdp_request.response = NULL;
    smbios_request.response = NULL;
}

static void test_memory(void) {
    reset_hardware();
    /* A packed, little-endian descriptor with deliberately unaligned fields. */
    _Alignas(16) uint8_t descriptor[16] = {0};
    uintptr_t base = (uintptr_t)descriptor;
    const uint8_t expected[16] = {0, 1, 2, 3, 4, 5, 6, 7, 0x88,
                                  9, 10, 11, 0xcc, 13, 0xee, 0xff};
    zk_ram_write64(base + 1, UINT64_C(0x8807060504030201));
    zk_ram_write32(base + 9, 0xcc0b0a09u);
    zk_ram_write16(base + 13, 0xee0d);
    zk_ram_write8(base + 15, 0xff);
    CHECK(!memcmp(expected, descriptor, sizeof(expected)));
    CHECK(zk_ram_read64(base + 1) == UINT64_C(0x8807060504030201));
    CHECK(zk_ram_read32(base + 9) == 0xcc0b0a09u);
    CHECK(zk_ram_read16(base + 13) == 0xee0d);
    CHECK(zk_ram_read8(base + 15) == 0xff);
    zk_dma_write_barrier();

    volatile uint8_t reg8 = 0;
    volatile uint16_t reg16 = 0;
    volatile uint32_t reg32 = 0;
    volatile uint64_t reg64 = 0;
    zk_mmio_write8((uintptr_t)&reg8, 1);
    zk_mmio_write16((uintptr_t)&reg16, 0x2345);
    zk_mmio_write32((uintptr_t)&reg32, 0x6789abcd);
    zk_mmio_write64((uintptr_t)&reg64, UINT64_C(0xef0123456789abcd));
    CHECK(reg8 == 1 && reg16 == 0x2345 && reg32 == 0x6789abcd);
    CHECK(reg64 == UINT64_C(0xef0123456789abcd));
    reg8 = UINT8_MAX; reg16 = UINT16_MAX; reg32 = UINT32_MAX; reg64 = UINT64_MAX;
    CHECK(zk_mmio_read8((uintptr_t)&reg8) == UINT8_MAX);
    CHECK(zk_mmio_read16((uintptr_t)&reg16) == UINT16_MAX);
    CHECK(zk_mmio_read32((uintptr_t)&reg32) == UINT32_MAX);
    CHECK(zk_mmio_read64((uintptr_t)&reg64) == UINT64_MAX);
    zk_dma_read_barrier();
    zk_dma_barrier();

    trap_expected = true;
    if (!setjmp(trap_jump)) { (void)zk_mmio_read32(base + 1); CHECK(false); }
    CHECK(trapped && strstr(trapped, "unaligned MMIO read"));
    if (!setjmp(trap_jump)) { zk_mmio_write64(base + 4, 0); CHECK(false); }
    CHECK(trapped && strstr(trapped, "unaligned MMIO write"));
    trap_expected = false;
}

int main(void) {
    test_graphics(); test_keyboard(); test_timer(); test_memory();
    test_boot_outputs(); test_boot_firmware();
    printf("Kernel runtime host regressions passed: %u checks\n", checks);
    return 0;
}
