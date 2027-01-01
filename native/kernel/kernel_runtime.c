#include "zsharp_kernel_runtime.h"
#include <limine.h>

/* These requests use Limine base revision 3, supported by the pinned loader. */
__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t request_start[] = LIMINE_REQUESTS_START_MARKER;
__attribute__((used, section(".limine_requests")))
static volatile uint64_t base_revision[] = LIMINE_BASE_REVISION(3);
__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID, .revision = 0,
};
__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memory_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID, .revision = 0,
};
__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID, .revision = 0,
};
__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST_ID, .revision = 0,
};
__attribute__((used, section(".limine_requests")))
static volatile struct limine_smbios_request smbios_request = {
    .id = LIMINE_SMBIOS_REQUEST_ID, .revision = 0,
};
__attribute__((used, section(".limine_requests")))
static volatile struct limine_stack_size_request stack_request = {
    .id = LIMINE_STACK_SIZE_REQUEST_ID, .revision = 0, .stack_size = 65536,
};
#include "zsharp_kernel_assets.h"
__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t request_end[] = LIMINE_REQUESTS_END_MARKER;

static struct limine_framebuffer *screen;
static uintptr_t cursor_x, cursor_y;
static uint32_t screen_background, screen_foreground;

#ifndef ZSHARP_KERNEL_TEST
uint8_t zk_io_read8(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
uint16_t zk_io_read16(uint16_t port) {
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
uint32_t zk_io_read32(uint16_t port) {
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
void zk_io_write8(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port) : "memory");
}
void zk_io_write16(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port) : "memory");
}
void zk_io_write32(uint16_t port, uint32_t value) {
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port) : "memory");
}

#endif /* privileged I/O is replaced only by the hosted runtime test */

#include "zsharp_kernel_memory.h"

#ifndef ZSHARP_KERNEL_TEST
static void serial_initialize(void) {
    zk_io_write8(0x3f9, 0);
    zk_io_write8(0x3fb, 0x80);
    zk_io_write8(0x3f8, 3);
    zk_io_write8(0x3f9, 0);
    zk_io_write8(0x3fb, 3);
    zk_io_write8(0x3fa, 0xc7);
    zk_io_write8(0x3fc, 0x0b);
}

#endif

static void serial_character(unsigned char value) {
    for (uintptr_t attempts = 0; attempts < 1000000; ++attempts) {
        if ((zk_io_read8(0x3fd) & 0x20) != 0) {
            zk_io_write8(0x3f8, value);
            return;
        }
        zk_cpu_pause();
    }
}

void zk_serial_write(const char *text) {
    if (!text) return;
    for (; *text; ++text) {
        if (*text == '\n') serial_character('\r');
        serial_character((unsigned char)*text);
    }
}

static char *format_number(uint64_t value, char buffer[21]) {
    char *cursor = buffer + 20;
    *cursor = 0;
    do {
        *--cursor = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    return cursor;
}

void zk_serial_number(uint64_t value) {
    char buffer[21];
    zk_serial_write(format_number(value, buffer));
}

/* A small original 5x7 ASCII console font. Lowercase is displayed uppercase;
 * serial output retains the original UTF-8 bytes. No heap or font library. */
static const uint8_t letters[26][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14}, {7,2,2,2,18,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
};
static const uint8_t digits[10][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14},
};

static uint8_t glyph_row(unsigned char value, unsigned row) {
    if (value >= 'a' && value <= 'z') value -= 'a' - 'A';
    if (value >= 'A' && value <= 'Z') return letters[value - 'A'][row];
    if (value >= '0' && value <= '9') return digits[value - '0'][row];
    switch (value) {
        case ' ': return 0;
        case '#': return row == 1 || row == 4 ? 31 : 10;
        case '.': return row == 6 ? 4 : 0;
        case ',': return row == 5 ? 4 : row == 6 ? 8 : 0;
        case ':': return row == 2 || row == 5 ? 4 : 0;
        case '-': return row == 3 ? 14 : 0;
        case '_': return row == 6 ? 31 : 0;
        case '=': return row == 2 || row == 4 ? 31 : 0;
        case '/': return row < 5 ? (uint8_t)(1u << row) : 0;
        case '!': return row < 4 || row == 6 ? 4 : 0;
        case '[': return row == 0 || row == 6 ? 14 : 8;
        case ']': return row == 0 || row == 6 ? 14 : 2;
        case '(': return row == 0 || row == 6 ? 2 : 4;
        case ')': return row == 0 || row == 6 ? 8 : 4;
        default: return row == 0 ? 14 : row == 1 ? 17 : row == 2 ? 2 : row == 3 ? 4 : row == 6 ? 4 : 0;
    }
}

static uint32_t channel(uint8_t value, uint8_t bits, uint8_t shift) {
    return (uint32_t)((uint64_t)value * ((1u << bits) - 1u) / 255u) << shift;
}

static uint32_t color(uint8_t red, uint8_t green, uint8_t blue) {
    return channel(red, screen->red_mask_size, screen->red_mask_shift)
        | channel(green, screen->green_mask_size, screen->green_mask_shift)
        | channel(blue, screen->blue_mask_size, screen->blue_mask_shift);
}

static uint32_t rgb_color(uint32_t rgb) {
    return color((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

static void rectangle_color(uintptr_t x, uintptr_t y, uintptr_t width,
                            uintptr_t height, uint32_t pixel) {
    if (!screen || x >= screen->width || y >= screen->height) return;
    if (width > screen->width - x) width = (uintptr_t)screen->width - x;
    if (height > screen->height - y) height = (uintptr_t)screen->height - y;
    for (uintptr_t row = 0; row < height; ++row) {
        volatile uint32_t *line = (volatile uint32_t *)((uintptr_t)screen->address + (y + row) * screen->pitch);
        for (uintptr_t column = 0; column < width; ++column) line[x + column] = pixel;
    }
}

static void clear_screen(void) {
    if (screen) rectangle_color(0, 0, (uintptr_t)screen->width, (uintptr_t)screen->height, screen_background);
}

void zk_graphics_clear(uint32_t rgb) {
    if (screen) rectangle_color(0, 0, (uintptr_t)screen->width, (uintptr_t)screen->height, rgb_color(rgb));
}

void zk_graphics_rectangle(uintptr_t x, uintptr_t y, uintptr_t width,
                           uintptr_t height, uint32_t rgb) {
    if (screen) rectangle_color(x, y, width, height, rgb_color(rgb));
}

void zk_graphics_circle(uintptr_t x, uintptr_t y, uintptr_t radius, uint32_t rgb) {
    uintptr_t left, top, right, bottom;
    uint32_t pixel;
    /* A 64-bit distance squared fits in 128 bits. Subtract before comparing
     * the other square so even UINTPTR_MAX radii cannot overflow a sum. */
    unsigned __int128 radius_squared = (unsigned __int128)radius * radius;
    if (!screen) return;
    left = x > radius ? x - radius : 0;
    top = y > radius ? y - radius : 0;
    if (left >= screen->width || top >= screen->height) return;
    right = radius > UINTPTR_MAX - x ? UINTPTR_MAX : x + radius;
    bottom = radius > UINTPTR_MAX - y ? UINTPTR_MAX : y + radius;
    if (right >= screen->width) right = (uintptr_t)screen->width - 1;
    if (bottom >= screen->height) bottom = (uintptr_t)screen->height - 1;
    pixel = rgb_color(rgb);
    for (uintptr_t row = top; row <= bottom; ++row) {
        uintptr_t dy = row >= y ? row - y : y - row;
        unsigned __int128 remaining = radius_squared - (unsigned __int128)dy * dy;
        volatile uint32_t *line = (volatile uint32_t *)((uintptr_t)screen->address + row * screen->pitch);
        for (uintptr_t column = left; column <= right; ++column) {
            uintptr_t dx = column >= x ? column - x : x - column;
            if ((unsigned __int128)dx * dx <= remaining) line[column] = pixel;
        }
    }
}

static int scaled_coordinate(uintptr_t origin, unsigned index, uintptr_t scale,
                              uintptr_t *coordinate) {
    if (index && scale > (UINTPTR_MAX - origin) / index) return 0;
    *coordinate = origin + index * scale;
    return 1;
}

static void glyph_color(uintptr_t x, uintptr_t y, unsigned char value,
                        uint32_t pixel, uintptr_t scale) {
    for (unsigned row = 0; row < 7; ++row) {
        uint8_t bits = glyph_row(value, row);
        uintptr_t py;
        if (!scaled_coordinate(y, row, scale, &py)) continue;
        for (unsigned column = 0; column < 5; ++column) {
            uintptr_t px;
            if ((bits & (1u << (4 - column))) && scaled_coordinate(x, column, scale, &px))
                rectangle_color(px, py, scale, scale, pixel);
        }
    }
}

void zk_graphics_text(uintptr_t x, uintptr_t y, const char *text,
                      uint32_t rgb, uintptr_t scale) {
    uintptr_t origin = x;
    uint32_t pixel;
    if (!screen || !text || !scale || x >= screen->width || y >= screen->height) return;
    pixel = rgb_color(rgb);
    for (; *text; ++text) {
        if (*text == '\n') {
            if (!scaled_coordinate(y, 8, scale, &y) || y >= screen->height) return;
            x = origin;
        } else if (*text == '\r') x = origin;
        else {
            if (x < screen->width) glyph_color(x, y, (unsigned char)*text, pixel, scale);
            if (!scaled_coordinate(x, 6, scale, &x)) return;
        }
    }
}

void zk_graphics_number(uintptr_t x, uintptr_t y, uint64_t value,
                        uint32_t rgb, uintptr_t scale) {
    char buffer[21];
    zk_graphics_text(x, y, format_number(value, buffer), rgb, scale);
}

static int framebuffer_initialize(struct limine_framebuffer *candidate) {
    uint32_t red, green, blue;
    uintptr_t span;
    screen = NULL;
    if (!candidate || !candidate->address || candidate->bpp != 32 || candidate->memory_model != LIMINE_FRAMEBUFFER_RGB ||
        !candidate->width || !candidate->height || candidate->width > 16384 || candidate->height > 16384 ||
        candidate->pitch < candidate->width * 4 || candidate->pitch > 1024 * 1024 ||
        ((uintptr_t)candidate->address & 3) || (candidate->pitch & 3) ||
        !candidate->red_mask_size || !candidate->green_mask_size || !candidate->blue_mask_size ||
        candidate->red_mask_size > 8 || candidate->green_mask_size > 8 || candidate->blue_mask_size > 8 ||
        candidate->red_mask_shift + candidate->red_mask_size > 32 ||
        candidate->green_mask_shift + candidate->green_mask_size > 32 ||
        candidate->blue_mask_shift + candidate->blue_mask_size > 32) return 0;
    red = ((1u << candidate->red_mask_size) - 1u) << candidate->red_mask_shift;
    green = ((1u << candidate->green_mask_size) - 1u) << candidate->green_mask_shift;
    blue = ((1u << candidate->blue_mask_size) - 1u) << candidate->blue_mask_shift;
    if ((red & green) || (red & blue) || (green & blue)) return 0;
    span = (uintptr_t)((candidate->height - 1) * candidate->pitch + candidate->width * 4);
    if ((uintptr_t)candidate->address > UINTPTR_MAX - span) return 0;
    screen = candidate;
    screen_background = color(12, 20, 32);
    screen_foreground = color(112, 240, 176);
    cursor_x = screen->width > 8 ? 8 : 0;
    cursor_y = screen->height > 8 ? 8 : 0;
    clear_screen();
    return 1;
}

static void console_character(unsigned char value) {
    if (!screen) return;
    if (value == '\r') { cursor_x = screen->width > 8 ? 8 : 0; return; }
    if (value == '\n') { cursor_x = screen->width > 8 ? 8 : 0; cursor_y += 18; }
    else {
        if (cursor_x >= screen->width || 12 > screen->width - cursor_x) {
            cursor_x = screen->width > 8 ? 8 : 0; cursor_y += 18;
        }
        if (cursor_y >= screen->height || 16 > screen->height - cursor_y) {
            clear_screen(); cursor_y = screen->height >= 24 ? 8 : 0;
        }
        rectangle_color(cursor_x, cursor_y, 12, 16, screen_background);
        glyph_color(cursor_x, cursor_y, value, screen_foreground, 2);
        cursor_x += 12;
    }
    if (cursor_y >= screen->height || 18 > screen->height - cursor_y) {
        clear_screen(); cursor_y = screen->height >= 26 ? 8 : 0;
    }
}

void zk_console_write(const char *text) {
    zk_serial_write(text);
    if (text) for (; *text; ++text) console_character((unsigned char)*text);
}
void zk_console_number(uint64_t value) {
    char buffer[21];
    zk_console_write(format_number(value, buffer));
}

uintptr_t zk_boot_direct_map_offset(void) { return (uintptr_t)hhdm_request.response->offset; }
uintptr_t zk_boot_memory_map_count(void) { return (uintptr_t)memory_request.response->entry_count; }
static struct limine_memmap_entry *memory_entry(uintptr_t index) {
    if (index >= memory_request.response->entry_count) zk_trap("memory map index out of bounds");
    return memory_request.response->entries[index];
}
uint64_t zk_boot_memory_map_base(uintptr_t index) { return memory_entry(index)->base; }
uint64_t zk_boot_memory_map_length(uintptr_t index) { return memory_entry(index)->length; }
uint64_t zk_boot_memory_map_type(uintptr_t index) { return memory_entry(index)->type; }
uintptr_t zk_boot_framebuffer_address(void) { return screen ? (uintptr_t)screen->address : 0; }
uintptr_t zk_boot_framebuffer_width(void) { return screen ? (uintptr_t)screen->width : 0; }
uintptr_t zk_boot_framebuffer_height(void) { return screen ? (uintptr_t)screen->height : 0; }
uintptr_t zk_boot_framebuffer_pitch(void) { return screen ? (uintptr_t)screen->pitch : 0; }

/* Enumerate Limine's original outputs independently of the renderer, even
 * when drawing to a backbuffer or when a pixel format is unsupported. */
static uintptr_t boot_output_count(const struct limine_framebuffer_response *reply) {
    if (!reply || !reply->framebuffers) return 0;
    uintptr_t available = UINTPTR_MAX - (uintptr_t)reply->framebuffers;
    if (reply->framebuffer_count > available / sizeof(*reply->framebuffers)) return 0;
    return (uintptr_t)reply->framebuffer_count;
}

uintptr_t zk_boot_output_count(void) { return boot_output_count(framebuffer_request.response); }

static struct limine_framebuffer *boot_output(uintptr_t index) {
    const struct limine_framebuffer_response *reply = framebuffer_request.response;
    return index < boot_output_count(reply) ? reply->framebuffers[index] : NULL;
}

#define BOOT_OUTPUT_FIELD(NAME, TYPE, FIELD) \
    TYPE zk_boot_output_##NAME(uintptr_t index) { \
        const struct limine_framebuffer *fb = boot_output(index); \
        return fb ? (TYPE)fb->FIELD : 0; \
    }
BOOT_OUTPUT_FIELD(address, uintptr_t, address)
BOOT_OUTPUT_FIELD(width, uintptr_t, width)
BOOT_OUTPUT_FIELD(height, uintptr_t, height)
BOOT_OUTPUT_FIELD(pitch, uintptr_t, pitch)
BOOT_OUTPUT_FIELD(bpp, uint16_t, bpp)
BOOT_OUTPUT_FIELD(model, uint8_t, memory_model)
BOOT_OUTPUT_FIELD(red_size, uint8_t, red_mask_size)
BOOT_OUTPUT_FIELD(red_shift, uint8_t, red_mask_shift)
BOOT_OUTPUT_FIELD(green_size, uint8_t, green_mask_size)
BOOT_OUTPUT_FIELD(green_shift, uint8_t, green_mask_shift)
BOOT_OUTPUT_FIELD(blue_size, uint8_t, blue_mask_size)
BOOT_OUTPUT_FIELD(blue_shift, uint8_t, blue_mask_shift)
BOOT_OUTPUT_FIELD(edid_address, uintptr_t, edid)
BOOT_OUTPUT_FIELD(edid_size, uintptr_t, edid_size)
#undef BOOT_OUTPUT_FIELD

/* Base revision 3 reports these as physical addresses. Do not dereference
 * them or assume that the firmware tables lie inside the direct map. */
uintptr_t zk_boot_rsdp_address(void) {
    const struct limine_rsdp_response *reply = rsdp_request.response;
    return reply ? (uintptr_t)reply->address : 0;
}
uintptr_t zk_boot_smbios32_address(void) {
    const struct limine_smbios_response *reply = smbios_request.response;
    return reply ? (uintptr_t)reply->entry_32 : 0;
}
uintptr_t zk_boot_smbios64_address(void) {
    const struct limine_smbios_response *reply = smbios_request.response;
    return reply ? (uintptr_t)reply->entry_64 : 0;
}

/* PC/AT polling input. The controller translates keyboard set 2 into set 1;
 * IRQs stay disabled. See IBM PS/2 Technical Reference, controller commands
 * 20h/60h/ADh/AEh, and Intel 8254 mode 0 for the timer below. */
#ifndef ZSHARP_KERNEL_IO_POLL_LIMIT
#define ZSHARP_KERNEL_IO_POLL_LIMIT 100000u
#endif
#ifndef ZSHARP_KERNEL_TIMER_POLL_LIMIT
#define ZSHARP_KERNEL_TIMER_POLL_LIMIT 100000000u
#endif
static bool keyboard_initialized, keyboard_available, keyboard_extended;
static uint8_t keyboard_pause_bytes;
static bool keyboard_held[2][128];

static void keyboard_clear(void) {
    for (unsigned bank = 0; bank < 2; ++bank)
        for (unsigned index = 0; index < 128; ++index) keyboard_held[bank][index] = false;
    keyboard_extended = false;
    keyboard_pause_bytes = 0;
}

static void keyboard_byte(uint8_t byte) {
    if (keyboard_pause_bytes) { --keyboard_pause_bytes; return; }
    if (byte == 0xe1) { keyboard_pause_bytes = 5; keyboard_extended = false; return; }
    if (byte == 0xe0) { keyboard_extended = true; return; }
    if (byte == 0 || byte == 0xff || byte == 0xfa || byte == 0xfe || byte == 0xfc || byte == 0xfd) {
        keyboard_extended = false;
        return;
    }
    {
        unsigned code = byte & 0x7fu;
        unsigned bank = keyboard_extended ? 1 : 0;
        keyboard_extended = false;
        /* Print Screen's synthetic E0 Shift bytes are not real modifiers. */
        if (bank && (code == 0x2a || code == 0x36)) return;
        if (code) keyboard_held[bank][code] = (byte & 0x80u) == 0;
    }
}

static int controller_wait_write(void) {
    for (unsigned attempts = 0; attempts < ZSHARP_KERNEL_IO_POLL_LIMIT; ++attempts) {
        uint8_t status = zk_io_read8(0x64);
        if (status == 0xff) return 0;
        if (!(status & 2)) return 1;
        zk_cpu_pause();
    }
    return 0;
}

static int controller_write(uint16_t port, uint8_t byte) {
    if (!controller_wait_write()) return 0;
    zk_io_write8(port, byte);
    return 1;
}

static int controller_read(uint8_t *byte) {
    for (unsigned attempts = 0; attempts < ZSHARP_KERNEL_IO_POLL_LIMIT; ++attempts) {
        uint8_t status = zk_io_read8(0x64);
        if (status == 0xff) return 0;
        if (status & 1) {
            uint8_t value = zk_io_read8(0x60);
            if (!(status & 0xe0)) { *byte = value; return 1; }
        }
        zk_cpu_pause();
    }
    return 0;
}

static int keyboard_command(uint8_t command) {
    for (unsigned resend = 0; resend < 3; ++resend) {
        uint8_t reply;
        if (!controller_write(0x60, command)) return 0;
        for (unsigned response = 0; response < 32; ++response) {
            if (!controller_read(&reply)) return 0;
            if (reply == 0xfa) return 1;
            if (reply == 0xfe) break;
            keyboard_byte(reply);
        }
    }
    return 0;
}

static void keyboard_initialize(void) {
    uint8_t config;
    if (keyboard_initialized) return;
    keyboard_initialized = true;
    keyboard_clear();
    if (!controller_write(0x64, 0xad)) return;
    for (unsigned discard = 0; discard < 256; ++discard) {
        uint8_t status = zk_io_read8(0x64);
        if (!(status & 1) || status == 0xff) break;
        (void)zk_io_read8(0x60);
    }
    if (!controller_write(0x64, 0x20) || !controller_read(&config)) goto unavailable;
    /* Preserve auxiliary-clock/system bits, disable both IRQs, enable port 1
     * and standard set-2-to-set-1 translation. Do not reset the whole 8042. */
    config = (uint8_t)((config | 0x40u) & ~0x13u);
    if (!controller_write(0x64, 0x60) || !controller_write(0x60, config) ||
        !controller_write(0x64, 0xae) || !keyboard_command(0xf5) ||
        !keyboard_command(0xf0) || !keyboard_command(0x02) || !keyboard_command(0xf4)) goto unavailable;
    keyboard_available = true;
    return;
unavailable:
    /* A failed probe must not leave the keyboard clock disabled. */
    (void)controller_write(0x64, 0xae);
    (void)controller_write(0x60, 0xf4);
    keyboard_clear();
}

static void keyboard_poll(void) {
    if (!keyboard_available) return;
    for (unsigned count = 0; count < 256; ++count) {
        uint8_t status = zk_io_read8(0x64);
        uint8_t byte;
        if (status == 0xff) { keyboard_available = false; keyboard_clear(); return; }
        if (!(status & 1)) return;
        byte = zk_io_read8(0x60);
        if (status & 0xc0) { keyboard_clear(); continue; }
        if (!(status & 0x20)) keyboard_byte(byte);
    }
}

bool zk_input_key_down(uint16_t set1_scan_code) {
    keyboard_initialize();
    keyboard_poll();
    return keyboard_available && set1_scan_code < 128 &&
           (keyboard_held[0][set1_scan_code] || keyboard_held[1][set1_scan_code]);
}

void zk_time_sleep_ms(uint32_t milliseconds) {
    keyboard_initialize();
    keyboard_poll();
    while (milliseconds) {
        uint32_t chunk = milliseconds > 50 ? 50 : milliseconds;
        uint16_t ticks = (uint16_t)(((uint64_t)chunk * 1193182u + 999u) / 1000u);
        uint8_t original = zk_io_read8(0x61);
        unsigned polls;
        /* Reserve PIT channel 2, keep the PC speaker off, and wait on OUT2.
         * Poll count is only a dead-hardware watchdog, never the delay clock. */
        zk_io_write8(0x61, (uint8_t)(original & ~3u));
        zk_io_write8(0x43, 0xb0); /* channel 2, low/high byte, mode 0, binary */
        zk_io_write8(0x42, (uint8_t)ticks);
        zk_io_write8(0x42, (uint8_t)(ticks >> 8));
        zk_io_write8(0x61, (uint8_t)((original & ~2u) | 1u));
        for (polls = 0; polls < ZSHARP_KERNEL_TIMER_POLL_LIMIT; ++polls) {
            if (zk_io_read8(0x61) & 0x20) break;
            if (!(polls & 255u)) keyboard_poll();
            zk_cpu_pause();
        }
        zk_io_write8(0x61, original);
        if (polls == ZSHARP_KERNEL_TIMER_POLL_LIMIT) zk_trap("PIT channel 2 timer did not complete");
        milliseconds -= chunk;
        keyboard_poll();
    }
}

#ifndef ZSHARP_KERNEL_TEST
void zk_cpu_pause(void) { __asm__ volatile("pause" ::: "memory"); }
_Noreturn void zk_cpu_halt(void) {
    for (;;) __asm__ volatile("cli; hlt" ::: "memory");
}
_Noreturn void zk_test_exit(uint32_t code) {
    zk_io_write32(0xf4, code);
    zk_cpu_halt();
}
_Noreturn void zk_trap(const char *reason) {
    zk_serial_write("\nZ# KERNEL TRAP: ");
    zk_serial_write(reason);
    zk_serial_write("\n");
    zk_test_exit(127);
}

/* Freestanding compilers may still emit these four routines. */
void *memcpy(void *destination, const void *source, size_t count) {
    volatile unsigned char *out = destination;
    const volatile unsigned char *in = source;
    for (size_t i = 0; i < count; ++i) out[i] = in[i];
    return destination;
}
void *memmove(void *destination, const void *source, size_t count) {
    volatile unsigned char *out = destination;
    const volatile unsigned char *in = source;
    if ((uintptr_t)out < (uintptr_t)in) for (size_t i = 0; i < count; ++i) out[i] = in[i];
    else for (size_t i = count; i; --i) out[i - 1] = in[i - 1];
    return destination;
}
void *memset(void *destination, int value, size_t count) {
    volatile unsigned char *out = destination;
    for (size_t i = 0; i < count; ++i) out[i] = (unsigned char)value;
    return destination;
}
int memcmp(const void *left, const void *right, size_t count) {
    const volatile unsigned char *a = left, *b = right;
    for (size_t i = 0; i < count; ++i) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

extern void zsharp_kernel_main(void);

void _start(void) {
    __asm__ volatile("cli; cld" ::: "memory");
    serial_initialize();
    if (!LIMINE_BASE_REVISION_SUPPORTED(base_revision)) zk_trap("unsupported Limine base revision");
    if (!hhdm_request.response || !memory_request.response || !memory_request.response->entry_count)
        zk_trap("missing boot memory information");
    (void)framebuffer_initialize(boot_output(0));
    zsharp_kernel_main();
    zk_cpu_halt();
}

#endif /* ZSHARP_KERNEL_TEST */
