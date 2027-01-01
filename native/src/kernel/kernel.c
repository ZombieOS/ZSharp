#include "kernel_ir.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ZKBuffer {
    char *data;
    size_t length, capacity;
    int failed;
} ZKBuffer;

typedef struct ZKBinding {
    const char *name;
    ZKType type;
    size_t index;
    unsigned scope;
} ZKBinding;

typedef struct ZKContext {
    ZKProgram *program;
    ZSharpDiagnostic *diagnostic;
    ZKFunction *function;
    size_t room_index;
    ZKBinding *bindings;
    size_t binding_count, binding_capacity, next_local;
    unsigned scope, loop_depth, expression_depth;
    int failed;
} ZKContext;

enum {
    ZK_INTR_ADDRESS = 1000,
    ZK_INTR_BITS_AND,
    ZK_INTR_BITS_OR,
    ZK_INTR_BITS_XOR,
    ZK_INTR_BITS_NOT,
    ZK_INTR_BITS_LEFT,
    ZK_INTR_BITS_RIGHT,
    ZK_INTR_UTF16,
    ZK_INTR_STORAGE,
    ZK_INTR_SLICE_AT,
    ZK_INTR_SLICE_VIEW
};

typedef struct ZKIntrinsic {
    const char *name, *c_name;
    ZKType result;
    size_t argument_count;
    ZKType arguments[5];
} ZKIntrinsic;

static const ZKIntrinsic intrinsics[] = {
    {"Kernel.asset.fileSize", "zk_asset_file_size", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.asset.fileSlice", "zk_asset_file_slice", ZK_TYPE_USIZE, 2, {ZK_TYPE_USIZE, ZK_TYPE_USIZE}},
    {"Kernel.asset.read8", "zk_asset_file_read8", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.serial.write", "zk_serial_write", ZK_TYPE_VOID, 1, {ZK_TYPE_STRING}},
    {"Kernel.serial.number", "zk_serial_number", ZK_TYPE_VOID, 1, {ZK_TYPE_U64}},
    {"Kernel.console.write", "zk_console_write", ZK_TYPE_VOID, 1, {ZK_TYPE_STRING}},
    {"Kernel.console.number", "zk_console_number", ZK_TYPE_VOID, 1, {ZK_TYPE_U64}},
    {"Kernel.graphics.clear", "zk_graphics_clear", ZK_TYPE_VOID, 1, {ZK_TYPE_U32}},
    {"Kernel.graphics.rectangle", "zk_graphics_rectangle", ZK_TYPE_VOID, 5,
        {ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_U32}},
    {"Kernel.graphics.circle", "zk_graphics_circle", ZK_TYPE_VOID, 4,
        {ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_U32}},
    {"Kernel.graphics.text", "zk_graphics_text", ZK_TYPE_VOID, 5,
        {ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_STRING, ZK_TYPE_U32, ZK_TYPE_USIZE}},
    {"Kernel.graphics.number", "zk_graphics_number", ZK_TYPE_VOID, 5,
        {ZK_TYPE_USIZE, ZK_TYPE_USIZE, ZK_TYPE_U64, ZK_TYPE_U32, ZK_TYPE_USIZE}},
    {"Kernel.input.keyDown", "zk_input_key_down", ZK_TYPE_STATUS, 1, {ZK_TYPE_U16}},
    {"Kernel.time.sleepMs", "zk_time_sleep_ms", ZK_TYPE_VOID, 1, {ZK_TYPE_U32}},
    {"Kernel.io.read8", "zk_io_read8", ZK_TYPE_U8, 1, {ZK_TYPE_U16}},
    {"Kernel.io.read16", "zk_io_read16", ZK_TYPE_U16, 1, {ZK_TYPE_U16}},
    {"Kernel.io.read32", "zk_io_read32", ZK_TYPE_U32, 1, {ZK_TYPE_U16}},
    {"Kernel.io.write8", "zk_io_write8", ZK_TYPE_VOID, 2, {ZK_TYPE_U16, ZK_TYPE_U8}},
    {"Kernel.io.write16", "zk_io_write16", ZK_TYPE_VOID, 2, {ZK_TYPE_U16, ZK_TYPE_U16}},
    {"Kernel.io.write32", "zk_io_write32", ZK_TYPE_VOID, 2, {ZK_TYPE_U16, ZK_TYPE_U32}},
    {"Kernel.memory.read8", "zk_memory_read8", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.memory.read16", "zk_memory_read16", ZK_TYPE_U16, 1, {ZK_TYPE_USIZE}},
    {"Kernel.memory.read32", "zk_memory_read32", ZK_TYPE_U32, 1, {ZK_TYPE_USIZE}},
    {"Kernel.memory.read64", "zk_memory_read64", ZK_TYPE_U64, 1, {ZK_TYPE_USIZE}},
    {"Kernel.memory.write8", "zk_memory_write8", ZK_TYPE_VOID, 2, {ZK_TYPE_USIZE, ZK_TYPE_U8}},
    {"Kernel.memory.write16", "zk_memory_write16", ZK_TYPE_VOID, 2, {ZK_TYPE_USIZE, ZK_TYPE_U16}},
    {"Kernel.memory.write32", "zk_memory_write32", ZK_TYPE_VOID, 2, {ZK_TYPE_USIZE, ZK_TYPE_U32}},
    {"Kernel.memory.write64", "zk_memory_write64", ZK_TYPE_VOID, 2, {ZK_TYPE_USIZE, ZK_TYPE_U64}},
#define ZK_ACCESS_PAIR(GROUP, WIDTH, TYPE) \
    {"Kernel." #GROUP ".read" #WIDTH, "zk_" #GROUP "_read" #WIDTH, TYPE, 1, {ZK_TYPE_USIZE}}, \
    {"Kernel." #GROUP ".write" #WIDTH, "zk_" #GROUP "_write" #WIDTH, ZK_TYPE_VOID, 2, {ZK_TYPE_USIZE, TYPE}}
    ZK_ACCESS_PAIR(ram, 8, ZK_TYPE_U8),
    ZK_ACCESS_PAIR(ram, 16, ZK_TYPE_U16),
    ZK_ACCESS_PAIR(ram, 32, ZK_TYPE_U32),
    ZK_ACCESS_PAIR(ram, 64, ZK_TYPE_U64),
    ZK_ACCESS_PAIR(mmio, 8, ZK_TYPE_U8),
    ZK_ACCESS_PAIR(mmio, 16, ZK_TYPE_U16),
    ZK_ACCESS_PAIR(mmio, 32, ZK_TYPE_U32),
    ZK_ACCESS_PAIR(mmio, 64, ZK_TYPE_U64),
#undef ZK_ACCESS_PAIR
    {"Kernel.dma.readBarrier", "zk_dma_read_barrier", ZK_TYPE_VOID, 0, {0}},
    {"Kernel.dma.writeBarrier", "zk_dma_write_barrier", ZK_TYPE_VOID, 0, {0}},
    {"Kernel.dma.barrier", "zk_dma_barrier", ZK_TYPE_VOID, 0, {0}},
    {"Kernel.boot.directMapOffset", "zk_boot_direct_map_offset", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.memoryMapCount", "zk_boot_memory_map_count", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.memoryMapBase", "zk_boot_memory_map_base", ZK_TYPE_U64, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.memoryMapLength", "zk_boot_memory_map_length", ZK_TYPE_U64, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.memoryMapType", "zk_boot_memory_map_type", ZK_TYPE_U64, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.framebufferAddress", "zk_boot_framebuffer_address", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.framebufferWidth", "zk_boot_framebuffer_width", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.framebufferHeight", "zk_boot_framebuffer_height", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.framebufferPitch", "zk_boot_framebuffer_pitch", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.outputCount", "zk_boot_output_count", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.outputAddress", "zk_boot_output_address", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputWidth", "zk_boot_output_width", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputHeight", "zk_boot_output_height", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputPitch", "zk_boot_output_pitch", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputBpp", "zk_boot_output_bpp", ZK_TYPE_U16, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputModel", "zk_boot_output_model", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputRedSize", "zk_boot_output_red_size", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputRedShift", "zk_boot_output_red_shift", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputGreenSize", "zk_boot_output_green_size", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputGreenShift", "zk_boot_output_green_shift", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputBlueSize", "zk_boot_output_blue_size", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputBlueShift", "zk_boot_output_blue_shift", ZK_TYPE_U8, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputEdidAddress", "zk_boot_output_edid_address", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.outputEdidSize", "zk_boot_output_edid_size", ZK_TYPE_USIZE, 1, {ZK_TYPE_USIZE}},
    {"Kernel.boot.rsdpAddress", "zk_boot_rsdp_address", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.smbios32Address", "zk_boot_smbios32_address", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.boot.smbios64Address", "zk_boot_smbios64_address", ZK_TYPE_USIZE, 0, {0}},
    {"Kernel.cpu.halt", "zk_cpu_halt", ZK_TYPE_VOID, 0, {0}},
    {"Kernel.cpu.pause", "zk_cpu_pause", ZK_TYPE_VOID, 0, {0}},
    {"Kernel.test.exit", "zk_test_exit", ZK_TYPE_VOID, 1, {ZK_TYPE_U32}}
};

static int buffer_add(ZKBuffer *buffer, const char *format, ...) {
    va_list arguments, copy;
    int count;
    size_t needed, capacity;
    char *resized;
    if (buffer->failed) return 0;
    va_start(arguments, format);
    va_copy(copy, arguments);
    count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (count < 0 || (size_t)count > SIZE_MAX - buffer->length - 1) {
        va_end(arguments);
        buffer->failed = 1;
        return 0;
    }
    needed = buffer->length + (size_t)count + 1;
    if (needed > buffer->capacity) {
        capacity = buffer->capacity ? buffer->capacity : 1024;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2) { capacity = needed; break; }
            capacity *= 2;
        }
        resized = (char *)realloc(buffer->data, capacity);
        if (resized == NULL) {
            va_end(arguments);
            buffer->failed = 1;
            return 0;
        }
        buffer->data = resized;
        buffer->capacity = capacity;
    }
    vsnprintf(buffer->data + buffer->length, buffer->capacity - buffer->length,
              format, arguments);
    va_end(arguments);
    buffer->length += (size_t)count;
    return 1;
}

static int fail_at(ZKContext *context, ZKLocation location, const char *format, ...) {
    va_list arguments;
    char message[256];
    const char *source = "<kernel>";
    if (!context->failed && context->diagnostic != NULL) {
        if (context->program->sources != NULL &&
            location.source_index < context->program->source_count &&
            context->program->sources[location.source_index].source_name != NULL)
            source = context->program->sources[location.source_index].source_name;
        if (strlen(source) > 90) source += strlen(source) - 90;
        va_start(arguments, format);
        vsnprintf(message, sizeof(message), format, arguments);
        va_end(arguments);
        context->diagnostic->line = location.line;
        context->diagnostic->column = location.column;
        snprintf(context->diagnostic->message, sizeof(context->diagnostic->message),
                 "%.90s: %.160s", source, message);
    }
    context->failed = 1;
    return 0;
}

static const char *type_name(ZKType type) {
    static const char *const names[] = {
        "<invalid>", "brain", "u8", "u16", "u32", "u64", "i8", "i16",
        "i32", "i64", "usize", "isize", "status", "<literal text>"
    };
    return type >= ZK_TYPE_INVALID && type <= ZK_TYPE_STRING ? names[type] : "<invalid>";
}

static const char *c_type(ZKType type) {
    static const char *const names[] = {
        "void", "void", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
        "int8_t", "int16_t", "int32_t", "int64_t", "uintptr_t", "intptr_t",
        "bool", "const char *"
    };
    return type >= ZK_TYPE_INVALID && type <= ZK_TYPE_STRING ? names[type] : "void";
}

static unsigned type_width(ZKType type) {
    switch (type) {
        case ZK_TYPE_U8: case ZK_TYPE_I8: return 8;
        case ZK_TYPE_U16: case ZK_TYPE_I16: return 16;
        case ZK_TYPE_U32: case ZK_TYPE_I32: return 32;
        case ZK_TYPE_U64: case ZK_TYPE_I64:
        case ZK_TYPE_USIZE: case ZK_TYPE_ISIZE: return 64;
        default: return 0;
    }
}

static int signed_type(ZKType type) {
    return type == ZK_TYPE_I8 || type == ZK_TYPE_I16 || type == ZK_TYPE_I32 ||
           type == ZK_TYPE_I64 || type == ZK_TYPE_ISIZE;
}

static int scalar_type(ZKType type) {
    return type_width(type) != 0 || type == ZK_TYPE_STATUS;
}

static uint64_t type_mask(ZKType type) {
    unsigned width = type_width(type);
    return width == 64 ? UINT64_MAX : width ? (UINT64_C(1) << width) - 1 : 1;
}

static uint64_t convert_bits(uint64_t bits, ZKType from, ZKType to) {
    if (to == ZK_TYPE_STATUS) return bits != 0;
    if (signed_type(from) && (bits & (UINT64_C(1) << (type_width(from) - 1))))
        bits |= ~type_mask(from);
    return bits & type_mask(to);
}

static int64_t signed_bits(uint64_t bits, ZKType type) {
    unsigned width = type_width(type);
    uint64_t magnitude;
    bits &= type_mask(type);
    if (!(bits & (UINT64_C(1) << (width - 1)))) return (int64_t)bits;
    magnitude = ((~bits) & type_mask(type)) + 1;
    if (magnitude == (UINT64_C(1) << 63)) return INT64_MIN;
    return -(int64_t)magnitude;
}

static int assignable(ZKType destination, ZKType source) {
    unsigned a = type_width(destination), b = type_width(source);
    if (destination == source) return 1;
    if (!a || !b) return 0;
    if (signed_type(destination) == signed_type(source)) return a >= b;
    return signed_type(destination) && a > b;
}

static ZKType common_integer(ZKType a, ZKType b) {
    unsigned aw = type_width(a), bw = type_width(b);
    if (!aw || !bw) return ZK_TYPE_INVALID;
    if (assignable(a, b)) return a;
    if (assignable(b, a)) return b;
    return ZK_TYPE_INVALID;
}

static int identifier(const char *name) {
    const unsigned char *cursor = (const unsigned char *)name;
    if (cursor == NULL || !((*cursor >= 'A' && *cursor <= 'Z') ||
        (*cursor >= 'a' && *cursor <= 'z') || *cursor == '_')) return 0;
    for (cursor++; *cursor; cursor++)
        if (!((*cursor >= 'A' && *cursor <= 'Z') || (*cursor >= 'a' && *cursor <= 'z') ||
              (*cursor >= '0' && *cursor <= '9') || *cursor == '_')) return 0;
    return 1;
}

static int module_identifier(const char *name) {
    const unsigned char *cursor = (const unsigned char *)name;
    int first = 1;
    if (cursor == NULL || *cursor == 0) return 0;
    for (; *cursor; cursor++) {
        if (*cursor == '.') { if (first) return 0; first = 1; continue; }
        if (!((*cursor >= 'A' && *cursor <= 'Z') || (*cursor >= 'a' && *cursor <= 'z') ||
              *cursor == '_' || (!first && *cursor >= '0' && *cursor <= '9'))) return 0;
        first = 0;
    }
    return !first;
}

static int same_room_name(ZKProgram *program, size_t a, size_t b) {
    return program->rooms[a].location.source_index == program->rooms[b].location.source_index &&
           !strcmp(program->rooms[a].name, program->rooms[b].name);
}

static int name_part(const char *text, size_t length, const char *expected) {
    return strlen(expected) == length && memcmp(text, expected, length) == 0;
}

static const char *source_package(const ZSharpKernelSource *source) {
    return source->package_id == NULL ? "" : source->package_id;
}

static const char *source_dependencies(const ZSharpKernelSource *source) {
    return source->dependency_ids == NULL ? "" : source->dependency_ids;
}

static int dependency_contains(const char *dependencies, const char *pid, size_t length) {
    const char *cursor = dependencies;
    while (*cursor) {
        const char *comma = strchr(cursor, ',');
        size_t part_length = comma == NULL ? strlen(cursor) : (size_t)(comma - cursor);
        if (part_length == length && !memcmp(cursor, pid, length)) return 1;
        if (comma == NULL) break;
        cursor = comma + 1;
    }
    return 0;
}

static int dependency_lists_equal(const char *a, const char *b) {
    size_t count_a = 0, count_b = 0;
    const char *cursor;
    for (cursor = a; *cursor;) {
        const char *comma = strchr(cursor, ',');
        size_t length = comma == NULL ? strlen(cursor) : (size_t)(comma - cursor);
        if (!dependency_contains(b, cursor, length)) return 0;
        count_a++;
        if (comma == NULL) break;
        cursor = comma + 1;
    }
    for (cursor = b; *cursor;) {
        const char *comma = strchr(cursor, ',');
        count_b++;
        if (comma == NULL) break;
        cursor = comma + 1;
    }
    return count_a == count_b;
}

static int identifier_part(const char *text, size_t length) {
    if (!length || length > 128) return 0;
    for (size_t index = 0; index < length; index++) {
        unsigned char c = (unsigned char)text[index];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
              (index && c >= '0' && c <= '9'))) return 0;
    }
    return 1;
}

static int check_package_metadata(ZKContext *context, size_t source_index) {
    const ZSharpKernelSource *source = &context->program->sources[source_index];
    const char *package = source_package(source), *dependencies = source_dependencies(source);
    const char *cursor = dependencies;
    ZKLocation location = {source_index, 1, 1};
    if (*package && !identifier_part(package, strlen(package)))
        return fail_at(context, location, "kernel package PID must be an identifier of at most 128 characters");
    if (strlen(dependencies) > 128u * 129u)
        return fail_at(context, location, "kernel dependency metadata is too large");
    while (*cursor) {
        const char *comma = strchr(cursor, ',');
        size_t length = comma == NULL ? strlen(cursor) : (size_t)(comma - cursor);
        int found = 0;
        if (!identifier_part(cursor, length) || (comma != NULL && comma[1] == 0))
            return fail_at(context, location, "kernel dependencies must be comma-separated package identifiers");
        if (name_part(cursor, length, package))
            return fail_at(context, location, "kernel package '%s' cannot declare itself as a dependency", package);
        for (const char *previous = dependencies; previous < cursor;) {
            const char *end = strchr(previous, ',');
            size_t previous_length = end == NULL ? strlen(previous) : (size_t)(end - previous);
            if (previous_length == length && !memcmp(previous, cursor, length))
                return fail_at(context, location, "duplicate kernel dependency '%.*s'", (int)length, cursor);
            if (end == NULL) break;
            previous = end + 1;
        }
        for (size_t index = 0; index < context->program->source_count; index++)
            if (name_part(cursor, length, source_package(&context->program->sources[index]))) {
                found = 1;
                break;
            }
        if (!found)
            return fail_at(context, location, "declared kernel dependency '%.*s' is missing from the source closure",
                           (int)length, cursor);
        if (comma == NULL) break;
        cursor = comma + 1;
    }
    for (size_t index = 0; index < source_index; index++)
        if (!strcmp(package, source_package(&context->program->sources[index])) &&
            !dependency_lists_equal(dependencies, source_dependencies(&context->program->sources[index])))
            return fail_at(context, location, "inconsistent direct dependencies for kernel package '%s'",
                           *package ? package : "<root>");
    return 1;
}

static int package_has_module(ZKProgram *program, const char *package,
                                const char *module, size_t module_length) {
    for (size_t index = 0; index < program->source_count; index++)
        if (!strcmp(package, source_package(&program->sources[index])) &&
            name_part(module, module_length, program->sources[index].module_name)) return 1;
    return 0;
}

static size_t function_in_package(ZKContext *context, const char *package,
                                  const char *module, size_t module_length,
                                  const char *room_name, size_t room_length,
                                  const char *function_name) {
    for (size_t index = 0; index < context->program->function_count; index++) {
        ZKFunction *function = &context->program->functions[index];
        ZKRoom *room = &context->program->rooms[function->room_index];
        const ZSharpKernelSource *source = &context->program->sources[room->location.source_index];
        if (!strcmp(package, source_package(source)) &&
            name_part(module, module_length, source->module_name) &&
            name_part(room_name, room_length, room->name) &&
            !strcmp(function_name, function->name)) return index;
    }
    return SIZE_MAX;
}

static size_t function_target(ZKContext *context, const char *target, int root_entry) {
    const char *first = strchr(target, ':'), *second, *dot;
    const ZSharpKernelSource *caller = NULL;
    const char *package = "";
    size_t module_length, room_length;
    if (first == NULL || (second = strchr(first + 1, ':')) == NULL ||
        strchr(second + 1, ':') != NULL) return SIZE_MAX;
    module_length = (size_t)(first - target);
    room_length = (size_t)(second - first - 1);
    if (!root_entry) {
        ZKRoom *room = &context->program->rooms[context->room_index];
        caller = &context->program->sources[room->location.source_index];
        package = source_package(caller);
    }
    /* Resolve the module, not just a same-named function. A local module
     * shadows a package prefix even when the requested member is absent. */
    if (package_has_module(context->program, package, target, module_length))
        return function_in_package(context, package, target, module_length,
                                   first + 1, room_length, second + 1);
    if (root_entry || (dot = memchr(target, '.', module_length)) == NULL) return SIZE_MAX;
    {
        size_t prefix_length = (size_t)(dot - target);
        int self = name_part(target, prefix_length, package);
        const char *dependencies = source_dependencies(caller);
        if (!self && !dependency_contains(dependencies, target, prefix_length)) return SIZE_MAX;
        /* A PID is at most 128 bytes after metadata validation. */
        char target_package[129];
        if (!prefix_length || prefix_length >= sizeof(target_package)) return SIZE_MAX;
        memcpy(target_package, target, prefix_length);
        target_package[prefix_length] = 0;
        return function_in_package(context, target_package, dot + 1,
            module_length - prefix_length - 1, first + 1, room_length, second + 1);
    }
}

static size_t storage_index(ZKContext *context, const char *name) {
    for (size_t i = 0; i < context->program->storage_count; ++i) {
        ZKStorage *s = &context->program->storage[i];
        if (s->room_index == context->room_index && !strcmp(s->name, name)) return i;
    }
    return SIZE_MAX;
}

static int add_binding(ZKContext *context, const char *name, ZKType type,
                        ZKLocation location, size_t *index) {
    size_t cursor;
    ZKBinding *resized;
    if (storage_index(context, name) != SIZE_MAX)
        return fail_at(context, location, "local '%s' would hide fixed storage", name);
    for (cursor = context->binding_count; cursor > 0; cursor--)
        if (context->bindings[cursor - 1].scope == context->scope &&
            !strcmp(context->bindings[cursor - 1].name, name))
            return fail_at(context, location, "duplicate local '%s'", name);
    if (context->binding_count == context->binding_capacity) {
        size_t capacity = context->binding_capacity ? context->binding_capacity * 2 : 16;
        if (capacity > ZK_MAX_DECLARATIONS)
            return fail_at(context, location, "too many kernel local variables");
        resized = (ZKBinding *)realloc(context->bindings, capacity * sizeof(*resized));
        if (resized == NULL) return fail_at(context, location, "out of memory");
        context->bindings = resized;
        context->binding_capacity = capacity;
    }
    *index = context->next_local++;
    context->bindings[context->binding_count++] =
        (ZKBinding){name, type, *index, context->scope};
    return 1;
}

static int check_expression(ZKContext *context, ZKExpr *expression, ZKType expected);

static int check_argument(ZKContext *context, ZKExpr *expression, ZKType expected) {
    if (!check_expression(context, expression, expected)) return 0;
    if (!assignable(expected, expression->type))
        return fail_at(context, expression->location, "cannot implicitly convert %s to %s; use an explicit cast",
                       type_name(expression->type), type_name(expected));
    return 1;
}

static int check_name(ZKContext *context, ZKExpr *expression) {
    size_t index;
    for (index = context->binding_count; index > 0; index--) {
        ZKBinding *binding = &context->bindings[index - 1];
        if (!strcmp(binding->name, expression->text)) {
            expression->reference_kind = ZK_REF_LOCAL;
            expression->reference_index = binding->index;
            expression->type = binding->type;
            return 1;
        }
    }
    for (index = 0; index < context->program->global_count; index++) {
        ZKGlobal *global = &context->program->globals[index];
        if (global->room_index == context->room_index && !strcmp(global->name, expression->text)) {
            expression->reference_kind = ZK_REF_GLOBAL;
            expression->reference_index = index;
            expression->type = global->type;
            return 1;
        }
    }
    return fail_at(context, expression->location, "unknown kernel scalar '%s'", expression->text);
}

static int integer_literal(ZKContext *context, ZKExpr *expression, ZKType expected,
                            int negative) {
    char *end;
    uint64_t value, maximum;
    ZKType type = type_width(expected) ? expected : negative ? ZK_TYPE_I64 : ZK_TYPE_U64;
    const char *text = expression->text;
    int base = text[0] == '0' && (text[1] == 'x' || text[1] == 'X') ? 16 : 10;
    errno = 0;
    value = strtoull(text, &end, base);
    if (end == text || *end != 0 || errno == ERANGE ||
        (base == 16 && (text[2] == 0)) || text[0] == '-')
        return fail_at(context, expression->location, "kernel integer literal is invalid or exceeds u64");
    if (negative && !signed_type(type))
        return fail_at(context, expression->location, "negative literal does not fit %s; use an explicit cast", type_name(type));
    maximum = signed_type(type) ? (UINT64_C(1) << (type_width(type) - 1)) - (negative ? 0 : 1)
                               : type_mask(type);
    if (value > maximum)
        return fail_at(context, expression->location, "integer literal does not fit %s", type_name(type));
    expression->type = type;
    expression->is_constant = 1;
    expression->constant_bits = negative ? (UINT64_C(0) - value) & type_mask(type) : value;
    return 1;
}

static int literal_form(const ZKExpr *expression) {
    return expression->kind == ZK_EXPR_INTEGER ||
           (expression->kind == ZK_EXPR_UNARY && !strcmp(expression->text, "-") &&
            expression->left != NULL && expression->left->kind == ZK_EXPR_INTEGER);
}

static int check_binary(ZKContext *context, ZKExpr *expression, ZKType expected) {
    ZKExpr *left = expression->left, *right = expression->right;
    const char *operation = expression->text;
    ZKType hint = type_width(expected) ? expected : ZK_TYPE_INVALID, common;
    uint64_t a, b, result = 0;
    int comparison = !strcmp(operation, "==") || !strcmp(operation, "!=") ||
                     !strcmp(operation, "<") || !strcmp(operation, "<=") ||
                     !strcmp(operation, ">") || !strcmp(operation, ">=");
    int logical = !strcmp(operation, "and") || !strcmp(operation, "or") ||
                  !strcmp(operation, "&&") || !strcmp(operation, "||");
    if (left == NULL || right == NULL)
        return fail_at(context, expression->location, "invalid kernel binary expression");
    if (logical) {
        if (!check_argument(context, left, ZK_TYPE_STATUS) ||
            !check_argument(context, right, ZK_TYPE_STATUS)) return 0;
        expression->type = ZK_TYPE_STATUS;
        if (left->is_constant && right->is_constant) {
            expression->is_constant = 1;
            expression->constant_bits = (!strcmp(operation, "and") || !strcmp(operation, "&&"))
                ? left->constant_bits && right->constant_bits
                : left->constant_bits || right->constant_bits;
        }
        return 1;
    }
    if (!type_width(hint) && literal_form(left) && literal_form(right) &&
        (left->kind == ZK_EXPR_UNARY || right->kind == ZK_EXPR_UNARY))
        hint = ZK_TYPE_I64;
    if (!type_width(hint) && literal_form(left) && !literal_form(right)) {
        if (!check_expression(context, right, ZK_TYPE_INVALID) ||
            !check_expression(context, left, right->type)) return 0;
    } else {
        if (!check_expression(context, left, hint) ||
            !check_expression(context, right, type_width(hint) ? hint : left->type)) return 0;
    }
    if (left->type == ZK_TYPE_STATUS && right->type == ZK_TYPE_STATUS &&
        (!strcmp(operation, "==") || !strcmp(operation, "!="))) {
        expression->type = ZK_TYPE_STATUS;
        expression->cast_type = ZK_TYPE_STATUS;
        if (left->is_constant && right->is_constant) {
            expression->is_constant = 1;
            expression->constant_bits = !strcmp(operation, "==")
                ? left->constant_bits == right->constant_bits
                : left->constant_bits != right->constant_bits;
        }
        return 1;
    }
    common = common_integer(left->type, right->type);
    if (common == ZK_TYPE_INVALID)
        return fail_at(context, expression->location, "operator '%s' needs compatible integer operands; use explicit casts", operation);
    if (!comparison && strcmp(operation, "+") && strcmp(operation, "-") &&
        strcmp(operation, "*") && strcmp(operation, "/") && strcmp(operation, "%"))
        return fail_at(context, expression->location, "unsupported kernel operator '%s'", operation);
    expression->type = comparison ? ZK_TYPE_STATUS : common;
    /* Store the comparison/arithmetic operand type independently of its result. */
    expression->cast_type = common;
    if (!left->is_constant || !right->is_constant) return 1;
    a = convert_bits(left->constant_bits, left->type, common);
    b = convert_bits(right->constant_bits, right->type, common);
    if (!strcmp(operation, "+")) result = a + b;
    else if (!strcmp(operation, "-")) result = a - b;
    else if (!strcmp(operation, "*")) result = a * b;
    else if (!strcmp(operation, "/") || !strcmp(operation, "%")) {
        if (!b) return fail_at(context, expression->location, "constant kernel division/remainder by zero");
        if (signed_type(common)) {
            int64_t sa = signed_bits(a, common), sb = signed_bits(b, common);
            if (a == (UINT64_C(1) << (type_width(common) - 1)) && sb == -1)
                return fail_at(context, expression->location, "constant signed minimum divided by -1");
            result = (uint64_t)(!strcmp(operation, "/") ? sa / sb : sa % sb);
        } else result = !strcmp(operation, "/") ? a / b : a % b;
    } else if (!strcmp(operation, "==")) result = a == b;
    else if (!strcmp(operation, "!=")) result = a != b;
    else if (signed_type(common)) {
        int64_t sa = signed_bits(a, common), sb = signed_bits(b, common);
        if (!strcmp(operation, "<")) result = sa < sb;
        else if (!strcmp(operation, "<=")) result = sa <= sb;
        else if (!strcmp(operation, ">")) result = sa > sb;
        else result = sa >= sb;
    } else {
        if (!strcmp(operation, "<")) result = a < b;
        else if (!strcmp(operation, "<=")) result = a <= b;
        else if (!strcmp(operation, ">")) result = a > b;
        else result = a >= b;
    }
    expression->is_constant = 1;
    expression->constant_bits = result & type_mask(expression->type);
    return 1;
}

static int check_bits(ZKContext *context, ZKExpr *expression, ZKType expected,
                       size_t operation) {
    ZKExpr *a, *b = NULL;
    ZKType type;
    size_t count = operation == ZK_INTR_BITS_NOT ? 1 : 2;
    int shift = operation == ZK_INTR_BITS_LEFT || operation == ZK_INTR_BITS_RIGHT;
    uint64_t av, bv = 0, result;
    if (expression->argument_count != count)
        return fail_at(context, expression->location, "'%s' requires %zu arguments", expression->text, count);
    a = expression->arguments[0];
    if (!check_expression(context, a,
            type_width(expected) && !signed_type(expected) ? expected : ZK_TYPE_INVALID)) return 0;
    if (!type_width(a->type) || signed_type(a->type))
        return fail_at(context, a->location, "kernel bit operations require unsigned integers");
    type = a->type;
    if (count == 2) {
        b = expression->arguments[1];
        if (!check_argument(context, b, shift ? ZK_TYPE_USIZE : type)) return 0;
        if (shift && b->is_constant && b->constant_bits >= type_width(type))
            return fail_at(context, b->location, "shift count must be smaller than %u", type_width(type));
    }
    expression->reference_kind = ZK_REF_INTRINSIC;
    expression->reference_index = operation;
    expression->type = type;
    if (!a->is_constant || (b != NULL && !b->is_constant)) return 1;
    av = a->constant_bits;
    if (b != NULL) bv = b->constant_bits;
    if (operation == ZK_INTR_BITS_AND) result = av & bv;
    else if (operation == ZK_INTR_BITS_OR) result = av | bv;
    else if (operation == ZK_INTR_BITS_XOR) result = av ^ bv;
    else if (operation == ZK_INTR_BITS_NOT) result = ~av;
    else if (operation == ZK_INTR_BITS_LEFT) result = av << bv;
    else result = av >> bv;
    expression->is_constant = 1;
    expression->constant_bits = result & type_mask(type);
    return 1;
}

/* Functions cross the native boundary by declared symbol, never by the
 * order in which a project walker happened to encounter their rooms. */
static int valid_symbol(const char *symbol) {
    static const char *const reserved[] = {
        "asm", "auto", "break", "case", "char", "const", "continue", "default",
        "do", "double", "else", "enum", "extern", "float", "for", "goto", "if",
        "inline", "int", "long", "register", "restrict", "return", "short",
        "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
        "unsigned", "void", "volatile", "while", "alignas", "alignof", "bool",
        "constexpr", "false", "nullptr", "static_assert", "thread_local", "true",
        "typeof", "typeof_unqual", "NULL", "size_t", "ptrdiff_t", "wchar_t", "main",
        "int8_t", "int16_t", "int32_t", "int64_t", "intptr_t", "uintptr_t",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t", "intmax_t", "uintmax_t",
        "offsetof", "max_align_t", "SIZE_MAX", "WCHAR_MAX", "WCHAR_MIN",
        "PTRDIFF_MAX", "PTRDIFF_MIN", "INTPTR_MAX", "INTPTR_MIN", "UINTPTR_MAX"
    };
    if (!identifier_part(symbol, strlen(symbol)) || symbol[0] == '_' ||
        !strncmp(symbol, "z_", 2) || !strncmp(symbol, "zk_", 3) ||
        !strncmp(symbol, "zsharp_", 7)) return 0;
    /* The generated translation unit includes stdint.h on the target. */
    const char *width = symbol + (*symbol == 'U' || *symbol == 'u');
    if (!strncmp(width, "INT", 3) && (strstr(width, "_MAX") || strstr(width, "_MIN") ||
        strstr(width, "_WIDTH") || strstr(width, "_C"))) return 0;
    if (!strncmp(width, "int_fast", 8) || !strncmp(width, "int_least", 9)) return 0;
    for (size_t i = 0; i < sizeof(reserved) / sizeof(*reserved); ++i)
        if (!strcmp(symbol, reserved[i])) return 0;
    return 1;
}

static size_t signature_index(ZKContext *context, const char *target, ZKLocation at, int imported) {
    const char *separator = strchr(target, ':');
    ZKProgram *program = context->program;
    size_t module = program->rooms[context->room_index].location.source_index;
    const ZSharpKernelSource *source = &program->sources[module];
    size_t index = function_in_package(context, source_package(source), source->module_name,
        strlen(source->module_name), target, (size_t)(separator - target), separator + 1);
    if (index != SIZE_MAX) {
        ZKFunction *f = &program->functions[index];
        if (f->imported == imported && (f->room_index == context->room_index ||
                (f->is_public && program->rooms[f->room_index].is_public))) return index;
    }
    fail_at(context, at, imported ? "Function.invoke needs a visible imported signature '%s'" :
            "unknown, imported or private callback '%s'", target);
    return SIZE_MAX;
}

/* A callback refers to a defined function. Only imports accept callback
 * parameters, so comparing signatures has at most one level of nesting. */
static int same_signature(const ZKProgram *program, const ZKFunction *a, const ZKFunction *b) {
    if (a->return_type != b->return_type || a->parameter_count != b->parameter_count) return 0;
    for (size_t i = 0; i < a->parameter_count; ++i) {
        const ZKParameter *x = &a->parameters[i], *y = &b->parameters[i];
        if (x->type != y->type || x->kind != y->kind || x->pointee != y->pointee) return 0;
        if (x->kind == ZK_CALLBACK && !same_signature(program,
                &program->functions[x->callback_index], &program->functions[y->callback_index])) return 0;
    }
    return 1;
}

static int check_native_symbols(ZKContext *context) {
    ZKProgram *program = context->program;
    for (size_t i = 0; i < program->function_count; ++i) {
        ZKFunction *f = &program->functions[i];
        context->room_index = f->room_index;
        for (size_t j = 0; j < f->parameter_count; ++j) {
            ZKParameter *p = &f->parameters[j];
            if (p->kind != ZK_CALLBACK) continue;
            if (!f->imported)
                return fail_at(context, p->location, "callback parameters require a kernel import");
            p->callback_index = signature_index(context, p->callback, p->location, 0);
            if (p->callback_index == SIZE_MAX) return 0;
        }
        if (!f->symbol) continue;
        if (!valid_symbol(f->symbol))
            return fail_at(context, f->location, "invalid or reserved kernel ABI symbol '%s'", f->symbol);
    }
    for (size_t i = 0; i < program->function_count; ++i) {
        const ZKFunction *f = &program->functions[i];
        if (!f->symbol) continue;
        for (size_t j = 0; j < i; ++j) {
            const ZKFunction *other = &program->functions[j];
            if (!other->symbol || strcmp(f->symbol, other->symbol)) continue;
            if (!f->imported || !other->imported)
                return fail_at(context, f->location, "duplicate export or conflicting binding for native symbol '%s'", f->symbol);
            if (!same_signature(program, f, other))
                return fail_at(context, f->location, "conflicting import signatures for native symbol '%s'", f->symbol);
        }
    }
    return 1;
}

static int check_parameter(ZKContext *context, ZKExpr *value, const ZKParameter *parameter) {
    if (parameter->kind == ZK_CALLBACK) {
        if (value->kind != ZK_EXPR_CALLBACK)
            return fail_at(context, value->location, "callback requires Function.address(Room:Function)");
        size_t index = signature_index(context, value->text, value->location, 0);
        if (index == SIZE_MAX) return 0;
        if (!same_signature(context->program, &context->program->functions[index],
                            &context->program->functions[parameter->callback_index]))
            return fail_at(context, value->location, "callback signature mismatch for '%s'", value->text);
        value->reference_kind = ZK_REF_FUNCTION;
        value->reference_index = index;
        return 1;
    }
    if (!check_argument(context, value, parameter->type)) return 0;
    if (parameter->kind == ZK_OUT && value->reference_kind == ZK_REF_INTRINSIC &&
        value->reference_index == ZK_INTR_ADDRESS && value->arguments[0]->type != parameter->pointee)
        return fail_at(context, value->location, "out[%s] requires the address of a matching scalar",
                       type_name(parameter->pointee));
    return 1;
}

/* Compute layouts for x86_64 independently of the machine running zsharp.
 * The emitted C also checks each result against the target compiler. */
static size_t element_size(ZKType type) {
    return type == ZK_TYPE_STATUS ? 1 : type_width(type) / 8;
}

static ZKType layout_scalar(const char *name) {
    for (ZKType t = ZK_TYPE_U8; t <= ZK_TYPE_STATUS; ++t)
        if (!strcmp(name, type_name(t))) return t;
    return ZK_TYPE_INVALID;
}

static ZKRecord *layout_record(ZKContext *ctx, const char *name) {
    for (size_t i = 0; i < ctx->program->record_count; ++i) {
        ZKRecord *r = &ctx->program->records[i];
        if (r->room_index == ctx->room_index && !strcmp(r->name, name)) return r;
    }
    return NULL;
}

static int layout_type(ZKContext *ctx, const char *name, ZKLocation at, size_t *size, size_t *alignment) {
    ZKRecord *r = layout_record(ctx, name);
    *size = r ? r->size : element_size(layout_scalar(name));
    *alignment = r ? r->alignment : *size;
    if (!*size) return fail_at(ctx, at, "unknown kernel layout type '%s'", name);
    return 1;
}

static int layout_alignment(ZKContext *ctx, ZKLocation at, size_t *alignment, size_t minimum) {
    if (!*alignment) *alignment = minimum;
    if (*alignment < minimum || *alignment > 4096 || (*alignment & (*alignment - 1)))
        return fail_at(ctx, at, "alignment must be a power of two from %zu through 4096", minimum);
    return 1;
}

static int check_layouts(ZKContext *ctx) {
    ZKProgram *program = ctx->program;
    for (size_t i = 0; i < program->record_count; ++i) {
        ZKRecord *r = &program->records[i];
        ctx->room_index = r->room_index;
        if (layout_record(ctx, r->name) != r || layout_scalar(r->name) != ZK_TYPE_INVALID)
            return fail_at(ctx, r->location, "duplicate layout type '%s'", r->name);
        if (!r->field_count) return fail_at(ctx, r->location, "empty kernel record '%s'", r->name);
        uint64_t cursor = 0;
        size_t minimum = 1;
        for (size_t j = 0; j < r->field_count; ++j) {
            ZKField *f = &r->fields[j];
            for (size_t k = 0; k < j; ++k)
                if (!strcmp(r->fields[k].name, f->name))
                    return fail_at(ctx, f->location, "duplicate field '%s'", f->name);
            size_t width = element_size(f->type), align = r->packed ? 1 : width;
            if (align > minimum) minimum = align;
            cursor = (cursor + align - 1) / align * align;
            if (f->has_offset && f->offset != cursor)
                return fail_at(ctx, f->location, "offset of %s.%s is %" PRIu64 ", expected %zu",
                               r->name, f->name, cursor, f->offset);
            f->offset = (size_t)cursor;
            cursor += (uint64_t)width * f->count;
            if (cursor > INT32_MAX) return fail_at(ctx, f->location, "kernel record is too large");
        }
        if (!layout_alignment(ctx, r->location, &r->alignment, minimum)) return 0;
        cursor = (cursor + r->alignment - 1) / r->alignment * r->alignment;
        if (cursor > INT32_MAX) return fail_at(ctx, r->location, "kernel record is too large");
        if (r->size && r->size != cursor)
            return fail_at(ctx, r->location, "size of %s is %" PRIu64 ", expected %zu", r->name, cursor, r->size);
        r->size = (size_t)cursor;
    }
    for (size_t i = 0; i < program->storage_count; ++i) {
        ZKStorage *s = &program->storage[i];
        size_t alignment;
        ctx->room_index = s->room_index;
        if (storage_index(ctx, s->name) != i || layout_scalar(s->name) != ZK_TYPE_INVALID)
            return fail_at(ctx, s->location, "duplicate or reserved storage name '%s'", s->name);
        for (size_t j = 0; j < program->global_count; ++j)
            if (s->room_index == program->globals[j].room_index && !strcmp(s->name, program->globals[j].name))
                return fail_at(ctx, s->location, "storage conflicts with global '%s'", s->name);
        if (!layout_type(ctx, s->element, s->location, &s->stride, &alignment) ||
            !layout_alignment(ctx, s->location, &s->alignment, alignment)) return 0;
        if (s->count > INT32_MAX / s->stride)
            return fail_at(ctx, s->location, "fixed storage size exceeds kernel object limit");
    }
    return 1;
}

static int check_layout_call(ZKContext *ctx, ZKExpr *e) {
    int view = !strcmp(e->text, "Kernel.slice.view");
    int at = !strcmp(e->text, "Kernel.slice.at");
    size_t count = view ? 4 : at ? 2 : 1;
    if (e->argument_count != count || e->arguments[0]->kind != ZK_EXPR_NAME)
        return fail_at(ctx, e->location, "expected a name and %zu further arguments to '%s'", count - 1, e->text);
    ZKExpr *arg = e->arguments[0];
    e->type = ZK_TYPE_USIZE;
    e->reference_kind = ZK_REF_INTRINSIC;
    size_t size, alignment;
    if (at) {
        size_t index = storage_index(ctx, arg->text);
        if (index == SIZE_MAX) return fail_at(ctx, arg->location, "unknown fixed storage '%s'", arg->text);
        arg->reference_index = index;
        e->reference_index = ZK_INTR_SLICE_AT;
    } else if (!layout_type(ctx, arg->text, arg->location, &size, &alignment)) return 0;
    if (view || at) {
        if (view) {
            arg->reference_index = size;
            arg->constant_bits = alignment;
            e->reference_index = ZK_INTR_SLICE_VIEW;
        }
        for (size_t i = 1; i < count; ++i)
            if (!check_argument(ctx, e->arguments[i], ZK_TYPE_USIZE)) return 0;
        return 1;
    }
    e->is_constant = 1;
    if (!strcmp(e->text, "Kernel.layout.sizeOf")) e->constant_bits = size;
    else if (!strcmp(e->text, "Kernel.layout.alignOf")) e->constant_bits = alignment;
    else if (!strcmp(e->text, "Kernel.layout.offsetOf") && arg->left) {
        ZKRecord *r = layout_record(ctx, arg->text);
        if (r) for (size_t i = 0; i < r->field_count; ++i) {
            if (strcmp(r->fields[i].name, arg->left->text)) continue;
            e->constant_bits = r->fields[i].offset;
            return 1;
        }
        return fail_at(ctx, arg->location, "unknown field '%s.%s'", arg->text, arg->left->text);
    } else return fail_at(ctx, e->location, "unsupported kernel layout query '%s'", e->text);
    return 1;
}

static int check_call(ZKContext *context, ZKExpr *expression, ZKType expected) {
    size_t index, target;
    static const char *const bit_names[] = {"Kernel.bits.and", "Kernel.bits.or",
        "Kernel.bits.xor", "Kernel.bits.not", "Kernel.bits.shiftLeft", "Kernel.bits.shiftRight"};
    if (!strncmp(expression->text, "Kernel.layout.", 14) || !strcmp(expression->text, "Kernel.slice.at") ||
        !strcmp(expression->text, "Kernel.slice.view")) return check_layout_call(context, expression);
    if (!strcmp(expression->text, "Kernel.memory.utf16")) {
        if (expression->argument_count != 1 || expression->arguments[0]->kind != ZK_EXPR_STRING)
            return fail_at(context, expression->location, "Kernel.memory.utf16 requires one text literal");
        expression->reference_kind = ZK_REF_INTRINSIC;
        expression->reference_index = ZK_INTR_UTF16;
        expression->type = ZK_TYPE_USIZE;
        return 1;
    }
    if (!strcmp(expression->text, "Kernel.memory.addressOf")) {
        if (expression->argument_count != 1 ||
            expression->arguments[0]->kind != ZK_EXPR_NAME)
            return fail_at(context, expression->location, "Kernel.memory.addressOf requires one local/global scalar name");
        index = storage_index(context, expression->arguments[0]->text);
        if (index != SIZE_MAX) {
            expression->arguments[0]->reference_index = index;
            expression->reference_kind = ZK_REF_INTRINSIC;
            expression->reference_index = ZK_INTR_STORAGE;
            expression->type = ZK_TYPE_USIZE;
            return 1;
        }
        if (!check_expression(context, expression->arguments[0], ZK_TYPE_INVALID)) return 0;
        expression->reference_kind = ZK_REF_INTRINSIC;
        expression->reference_index = ZK_INTR_ADDRESS;
        expression->type = ZK_TYPE_USIZE;
        return 1;
    }
    for (index = 0; index < sizeof(bit_names) / sizeof(bit_names[0]); index++)
        if (!strcmp(expression->text, bit_names[index]))
            return check_bits(context, expression, expected, ZK_INTR_BITS_AND + index);
    for (index = 0; index < sizeof(intrinsics) / sizeof(intrinsics[0]); index++) {
        const ZKIntrinsic *intrinsic = &intrinsics[index];
        if (strcmp(expression->text, intrinsic->name)) continue;
        if (expression->argument_count != intrinsic->argument_count)
            return fail_at(context, expression->location, "'%s' requires %zu arguments",
                           expression->text, intrinsic->argument_count);
        for (size_t argument = 0; argument < expression->argument_count; argument++) {
            ZKExpr *value = expression->arguments[argument];
            if (intrinsic->arguments[argument] == ZK_TYPE_STRING && value->kind != ZK_EXPR_STRING)
                return fail_at(context, value->location, "'%s' text argument must be a literal; kernel text values are unsupported",
                               intrinsic->name);
            if (!check_argument(context, value, intrinsic->arguments[argument])) return 0;
        }
        expression->reference_kind = ZK_REF_INTRINSIC;
        expression->reference_index = index;
        expression->type = intrinsic->result;
        return 1;
    }
    if (expression->left) {
        if (!check_argument(context, expression->left, ZK_TYPE_USIZE)) return 0;
        if (expression->left->is_constant && !expression->left->constant_bits)
            return fail_at(context, expression->left->location, "Function.invoke cannot call a null address");
        target = signature_index(context, expression->text, expression->location, 1);
        if (target == SIZE_MAX) return 0;
    } else target = function_target(context, expression->text, 0);
    if (target == SIZE_MAX)
        return fail_at(context, expression->location, "unknown, undeclared or unsupported kernel call '%s'", expression->text);
    {
        ZKFunction *function = &context->program->functions[target];
        ZKRoom *room = &context->program->rooms[function->room_index];
        if (function->room_index != context->room_index &&
            (!function->is_public || !room->is_public))
            return fail_at(context, expression->location, "kernel call target '%s' is private", expression->text);
        if (expression->argument_count != function->parameter_count)
            return fail_at(context, expression->location, "'%s' requires %zu arguments",
                           expression->text, function->parameter_count);
        for (index = 0; index < expression->argument_count; index++)
            if (!check_parameter(context, expression->arguments[index], &function->parameters[index])) return 0;
        expression->reference_kind = ZK_REF_FUNCTION;
        expression->reference_index = target;
        expression->type = function->return_type;
    }
    return 1;
}

static int check_expression_inner(ZKContext *context, ZKExpr *expression, ZKType expected) {
    if (expression == NULL) return fail_at(context, (ZKLocation){0}, "missing kernel expression");
    expression->is_constant = 0;
    switch (expression->kind) {
        case ZK_EXPR_INTEGER:
            return integer_literal(context, expression, expected, 0);
        case ZK_EXPR_STATUS:
            if (strcmp(expression->text, "alive") && strcmp(expression->text, "dead"))
                return fail_at(context, expression->location, "invalid kernel status literal");
            expression->type = ZK_TYPE_STATUS;
            expression->is_constant = 1;
            expression->constant_bits = !strcmp(expression->text, "alive");
            return 1;
        case ZK_EXPR_STRING:
            expression->type = ZK_TYPE_STRING;
            return 1;
        case ZK_EXPR_NAME:
            return check_name(context, expression);
        case ZK_EXPR_BINARY:
            return check_binary(context, expression, expected);
        case ZK_EXPR_CALL:
            return check_call(context, expression, expected);
        case ZK_EXPR_CALLBACK:
            return fail_at(context, expression->location, "Function.address is only valid as a native callback argument");
        case ZK_EXPR_CAST:
            if (!scalar_type(expression->cast_type) ||
                !check_expression(context, expression->left, ZK_TYPE_INVALID))
                return context->failed ? 0 : fail_at(context, expression->location, "invalid kernel scalar cast");
            if (!scalar_type(expression->left->type))
                return fail_at(context, expression->location, "kernel casts require scalar integer/status operands");
            expression->type = expression->cast_type;
            expression->is_constant = expression->left->is_constant;
            if (expression->is_constant)
                expression->constant_bits = convert_bits(expression->left->constant_bits,
                    expression->left->type, expression->type);
            return 1;
        case ZK_EXPR_UNARY:
            if (expression->left == NULL)
                return fail_at(context, expression->location, "invalid kernel unary expression");
            if (!strcmp(expression->text, "-") && expression->left->kind == ZK_EXPR_INTEGER) {
                if (!integer_literal(context, expression->left, expected, 1)) return 0;
                expression->type = expression->left->type;
                expression->is_constant = 1;
                expression->constant_bits = expression->left->constant_bits;
                return 1;
            }
            if (!check_expression(context, expression->left,
                    !strcmp(expression->text, "not") || !strcmp(expression->text, "!")
                        ? ZK_TYPE_STATUS : expected)) return 0;
            if (!strcmp(expression->text, "not") || !strcmp(expression->text, "!")) {
                if (expression->left->type != ZK_TYPE_STATUS)
                    return fail_at(context, expression->location, "not requires a status operand");
                expression->type = ZK_TYPE_STATUS;
                if (expression->left->is_constant) {
                    expression->is_constant = 1;
                    expression->constant_bits = !expression->left->constant_bits;
                }
            } else {
                if ((!strcmp(expression->text, "-") || !strcmp(expression->text, "+")) &&
                    type_width(expression->left->type)) {
                    expression->type = expression->left->type;
                    expression->is_constant = expression->left->is_constant;
                    expression->constant_bits = !strcmp(expression->text, "-")
                        ? (UINT64_C(0) - expression->left->constant_bits) & type_mask(expression->type)
                        : expression->left->constant_bits;
                } else return fail_at(context, expression->location, "unsupported kernel unary operator '%s'", expression->text);
            }
            return 1;
        default:
            return fail_at(context, expression->location, "unsupported kernel expression");
    }
}

static int check_expression(ZKContext *context, ZKExpr *expression, ZKType expected) {
    int ok;
    if (context->expression_depth >= ZK_MAX_NESTING)
        return fail_at(context, expression ? expression->location : (ZKLocation){0},
                       "kernel expression nesting limit exceeded");
    context->expression_depth++;
    ok = check_expression_inner(context, expression, expected);
    context->expression_depth--;
    return ok;
}

static int statements_return(const ZKStmt *statement) {
    for (; statement != NULL; statement = statement->next) {
        if (statement->kind == ZK_STMT_RETURN) return 1;
        if (statement->kind == ZK_STMT_BLOCK && statements_return(statement->body)) return 1;
        if (statement->kind == ZK_STMT_IF && statement->has_else &&
            statements_return(statement->body) && statements_return(statement->else_body)) return 1;
    }
    return 0;
}

static int check_statements(ZKContext *context, ZKStmt *statement,
                             unsigned depth, int nested_scope) {
    size_t saved_count = context->binding_count;
    unsigned saved_scope = context->scope;
    int ok = 1;
    if (depth >= ZK_MAX_NESTING)
        return fail_at(context, statement ? statement->location : (ZKLocation){0},
                       "kernel statement nesting limit exceeded");
    if (nested_scope) context->scope++;
    for (; statement != NULL && ok; statement = statement->next) {
        switch (statement->kind) {
            case ZK_STMT_DECLARE:
                if (!scalar_type(statement->declared_type) || !identifier(statement->name))
                    ok = fail_at(context, statement->location, "kernel locals require a fixed-width scalar type and identifier");
                else if (statement->expression != NULL &&
                         !check_argument(context, statement->expression, statement->declared_type)) ok = 0;
                else ok = add_binding(context, statement->name, statement->declared_type,
                                       statement->location, &statement->local_index);
                break;
            case ZK_STMT_ASSIGN:
                if (statement->target == NULL || statement->target->kind != ZK_EXPR_NAME)
                    ok = fail_at(context, statement->location, "kernel assignment needs a local/global scalar name");
                else ok = check_expression(context, statement->target, ZK_TYPE_INVALID) &&
                          check_argument(context, statement->expression, statement->target->type);
                break;
            case ZK_STMT_EXPRESSION:
                if (statement->expression == NULL || statement->expression->kind != ZK_EXPR_CALL)
                    ok = fail_at(context, statement->location, "kernel expression statements must be calls");
                else ok = check_expression(context, statement->expression, ZK_TYPE_INVALID);
                break;
            case ZK_STMT_IF:
                if (!statement->has_else && context->function->return_type != ZK_TYPE_VOID)
                    ok = fail_at(context, statement->location,
                        "guard-if without else returns from its brain; valued functions require an explicit else");
                else ok = check_argument(context, statement->expression, ZK_TYPE_STATUS) &&
                    check_statements(context, statement->body, depth + 1, 1) &&
                    (!statement->has_else || check_statements(context, statement->else_body, depth + 1, 1));
                break;
            case ZK_STMT_LOOP:
                if (statement->expression != NULL &&
                    !check_argument(context, statement->expression, ZK_TYPE_STATUS)) { ok = 0; break; }
                context->loop_depth++;
                ok = check_statements(context, statement->body, depth + 1, 1);
                context->loop_depth--;
                break;
            case ZK_STMT_BREAK:
            case ZK_STMT_CONTINUE:
                if (!context->loop_depth)
                    ok = fail_at(context, statement->location, "loop.end/continue requires an enclosing loop");
                break;
            case ZK_STMT_RETURN:
                if (context->function->return_type == ZK_TYPE_VOID) {
                    if (statement->expression != NULL)
                        ok = fail_at(context, statement->location, "a brain cannot feed a value");
                } else if (statement->expression == NULL)
                    ok = fail_at(context, statement->location, "a valued kernel function must feed its declared type");
                else ok = check_argument(context, statement->expression, context->function->return_type);
                break;
            case ZK_STMT_BLOCK:
                ok = check_statements(context, statement->body, depth + 1, 1);
                break;
            default:
                ok = fail_at(context, statement->location, "unsupported hosted statement in kernel profile");
                break;
        }
    }
    if (nested_scope) context->binding_count = saved_count;
    context->scope = saved_scope;
    return ok;
}

static int check_program(ZKContext *context, const char *entry, size_t *entry_index) {
    ZKProgram *program = context->program;
    size_t index, other;
    for (index = 0; index < program->source_count; index++) {
        if (!check_package_metadata(context, index)) return 0;
        if (!module_identifier(program->sources[index].module_name))
            return fail_at(context, (ZKLocation){index, 1, 1}, "kernel module names must contain identifier segments separated by dots");
        for (other = 0; other < index; other++)
            if (!strcmp(source_package(&program->sources[index]), source_package(&program->sources[other])) &&
                !strcmp(program->sources[index].module_name, program->sources[other].module_name))
                return fail_at(context, (ZKLocation){index, 1, 1}, "duplicate kernel module '%s' in package '%s'",
                    program->sources[index].module_name, *source_package(&program->sources[index])
                        ? source_package(&program->sources[index]) : "<root>");
    }
    if (program->room_count > ZK_MAX_DECLARATIONS ||
        program->global_count > ZK_MAX_DECLARATIONS || program->function_count > ZK_MAX_DECLARATIONS)
        return fail_at(context, (ZKLocation){0, 1, 1}, "kernel declaration limit exceeded");
    for (index = 0; index < program->room_count; index++) {
        ZKRoom *room = &program->rooms[index];
        if (room->location.source_index >= program->source_count || !identifier(room->name))
            return fail_at(context, room->location, "invalid kernel room");
        for (other = 0; other < index; other++)
            if (same_room_name(program, index, other))
                return fail_at(context, room->location, "duplicate kernel room '%s'", room->name);
    }
    for (index = 0; index < program->global_count; index++) {
        ZKGlobal *global = &program->globals[index];
        if (global->room_index >= program->room_count || !identifier(global->name) || !scalar_type(global->type))
            return fail_at(context, global->location, "kernel globals require fixed-width scalar types");
        for (other = 0; other < index; other++)
            if (global->room_index == program->globals[other].room_index &&
                !strcmp(global->name, program->globals[other].name))
                return fail_at(context, global->location, "duplicate kernel global '%s'", global->name);
    }
    for (index = 0; index < program->function_count; index++) {
        ZKFunction *function = &program->functions[index];
        if (function->room_index >= program->room_count || !identifier(function->name) ||
            (function->return_type != ZK_TYPE_VOID && !scalar_type(function->return_type)))
            return fail_at(context, function->location, "kernel functions require brain or fixed-width scalar return types");
        if (function->parameter_count > 128)
            return fail_at(context, function->location, "kernel functions support at most 128 parameters");
        for (other = 0; other < function->parameter_count; other++)
            if (!scalar_type(function->parameters[other].type) || !identifier(function->parameters[other].name))
                return fail_at(context, function->parameters[other].location, "kernel parameters must be fixed-width scalars");
        for (other = 0; other < index; other++)
            if (function->room_index == program->functions[other].room_index &&
                !strcmp(function->name, program->functions[other].name))
                return fail_at(context, function->location, "duplicate kernel function '%s'", function->name);
    }
    if (!check_layouts(context) || !check_native_symbols(context)) return 0;
    if (entry && !strcmp(entry, "@efi")) {
        size_t i;
        for (i = 0; i < program->function_count; ++i) {
            ZKFunction *f = &program->functions[i];
            if (!f->symbol || strcmp(f->symbol, "efi_main")) continue;
            if (f->imported || *source_package(&program->sources[f->location.source_index]) ||
                f->return_type != ZK_TYPE_USIZE || f->parameter_count != 2 ||
                f->parameters[0].kind != ZK_VALUE || f->parameters[0].type != ZK_TYPE_USIZE ||
                f->parameters[1].kind != ZK_VALUE || f->parameters[1].type != ZK_TYPE_USIZE)
                return fail_at(context, f->location, "EFI needs a root usize function with two usize parameters and export[efi_main]");
            break;
        }
        if (i == program->function_count)
            return fail_at(context, (ZKLocation){0, 1, 1}, "missing EFI application entry export[efi_main]");
        entry = NULL;
    }
    *entry_index = entry == NULL ? SIZE_MAX : function_target(context, entry, 1);
    if (entry != NULL && *entry_index == SIZE_MAX)
        return fail_at(context, (ZKLocation){0, 1, 1}, "root kernel entry '%s' was not found; use Module:Room:Function", entry);
    if (entry != NULL) {
        ZKFunction *function = &program->functions[*entry_index];
        ZKRoom *room = &program->rooms[function->room_index];
        if (function->imported || !function->is_public || !room->is_public || function->return_type != ZK_TYPE_VOID ||
            function->parameter_count != 0)
            return fail_at(context, function->location, "kernel entry must be a noticed room's noticed brain with no parameters");
    }
    for (index = 0; index < program->global_count; index++) {
        ZKGlobal *global = &program->globals[index];
        context->room_index = global->room_index;
        if (global->initializer != NULL) {
            if (!check_argument(context, global->initializer, global->type)) return 0;
            if (!global->initializer->is_constant)
                return fail_at(context, global->location, "kernel globals require compile-time scalar initializers");
        }
    }
    for (index = 0; index < program->function_count; index++) {
        ZKFunction *function = &program->functions[index];
        context->function = function;
        context->room_index = function->room_index;
        context->binding_count = context->next_local = 0;
        context->scope = context->loop_depth = 0;
        for (other = 0; other < function->parameter_count; other++) {
            size_t local;
            if (!add_binding(context, function->parameters[other].name, function->parameters[other].type,
                             function->parameters[other].location, &local)) return 0;
        }
        if (function->imported) continue;
        if (!check_statements(context, function->body, 0, 0)) return 0;
        if (function->return_type != ZK_TYPE_VOID && !statements_return(function->body))
            return fail_at(context, function->location, "kernel function '%s' must feed a value on every path", function->name);
    }
    return 1;
}

typedef struct ZKEmitter {
    ZKBuffer output;
    const ZKProgram *program;
    size_t next_temporary;
    unsigned indent;
} ZKEmitter;

static void indentation(ZKEmitter *emitter) {
    for (unsigned index = 0; index < emitter->indent; index++)
        buffer_add(&emitter->output, "    ");
}

static char *format_text(const char *format, ...) {
    va_list arguments, copy;
    int count;
    char *text;
    va_start(arguments, format);
    va_copy(copy, arguments);
    count = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (count < 0) { va_end(arguments); return NULL; }
    text = (char *)malloc((size_t)count + 1);
    if (text != NULL) vsnprintf(text, (size_t)count + 1, format, arguments);
    va_end(arguments);
    return text;
}

static char *constant_c(ZKType type, uint64_t bits) {
    if (type == ZK_TYPE_STATUS) return format_text("%s", bits ? "true" : "false");
    if (signed_type(type)) {
        int64_t value = signed_bits(bits, type);
        if (value == INT64_MIN)
            return format_text("((%s)(-INT64_C(9223372036854775807) - 1))", c_type(type));
        if (value < 0)
            return format_text("((%s)(-INT64_C(%" PRIu64 ")))", c_type(type), (uint64_t)-value);
        return format_text("((%s)INT64_C(%" PRIu64 "))", c_type(type), (uint64_t)value);
    }
    return format_text("((%s)UINT64_C(%" PRIu64 "))", c_type(type), bits & type_mask(type));
}

static char *literal_c(const char *text, int utf16) {
    ZKBuffer buffer = {0};
    const unsigned char *cursor = (const unsigned char *)text;
    buffer_add(&buffer, "\"");
    for (; *cursor; cursor++) {
        if (*cursor == '"' || *cursor == '\\' || *cursor == '?') buffer_add(&buffer, "\\%c", *cursor);
        else if (*cursor >= 32 && (*cursor < 127 || utf16)) buffer_add(&buffer, "%c", *cursor);
        else buffer_add(&buffer, "\\%03o", *cursor);
    }
    buffer_add(&buffer, "\"");
    if (buffer.failed) { free(buffer.data); return NULL; }
    return buffer.data;
}

static char *emit_lvalue(const ZKExpr *expression) {
    return format_text(expression->reference_kind == ZK_REF_LOCAL ? "z_l_%zu" : "z_g_%zu",
                       expression->reference_index);
}

static char *emit_value(ZKEmitter *emitter, const ZKExpr *expression);

static void emit_function_name(ZKBuffer *output, const ZKProgram *program, size_t index) {
    const char *symbol = program->functions[index].symbol;
    if (symbol) buffer_add(output, "%s", symbol);
    else buffer_add(output, "z_f_%zu", index);
}

static char *temporary(ZKEmitter *emitter, ZKType type, const char *value) {
    char *name = format_text("z_t_%zu", emitter->next_temporary++);
    if (name == NULL || value == NULL) {
        emitter->output.failed = 1;
        free(name);
        return NULL;
    }
    indentation(emitter);
    buffer_add(&emitter->output, "const %s %s = %s;\n", c_type(type), name, value);
    return name;
}

static void emit_parameters(ZKBuffer *buffer, const ZKProgram *program, const ZKFunction *function);

static char *emit_call(ZKEmitter *emitter, const ZKExpr *expression) {
    ZKBuffer call = {0};
    char *value = NULL, *result = NULL;
    char **arguments = NULL;
    size_t index;
    if (expression->reference_kind == ZK_REF_INTRINSIC &&
        expression->reference_index == ZK_INTR_UTF16) {
        value = literal_c(expression->arguments[0]->text, 1);
        if (value) result = format_text("((uintptr_t)u%s)", value);
        free(value);
        if (!result) emitter->output.failed = 1;
        return result;
    }
    if (expression->reference_kind == ZK_REF_INTRINSIC &&
        (expression->reference_index == ZK_INTR_STORAGE || expression->reference_index == ZK_INTR_SLICE_AT ||
         expression->reference_index == ZK_INTR_SLICE_VIEW)) {
        const ZKExpr *first = expression->arguments[0];
        if (expression->reference_index == ZK_INTR_STORAGE)
            return format_text("((uintptr_t)z_storage_%zu)", first->reference_index);
        char *base, *count;
        size_t stride, alignment;
        if (expression->reference_index == ZK_INTR_SLICE_AT) {
            const ZKStorage *s = &emitter->program->storage[first->reference_index];
            base = format_text("((uintptr_t)z_storage_%zu)", first->reference_index);
            count = format_text("%zu", s->count);
            stride = s->stride;
            alignment = s->alignment;
        } else {
            base = emit_value(emitter, expression->arguments[1]);
            count = emit_value(emitter, expression->arguments[2]);
            stride = first->reference_index;
            alignment = (size_t)first->constant_bits;
        }
        char *subscript = emit_value(emitter, expression->arguments[expression->argument_count - 1]);
        if (base && count && subscript)
            value = format_text("z_slice(%s, %s, %s, %zu, %zu)", base, count, subscript, stride, alignment);
        free(base);
        free(count);
        free(subscript);
        result = temporary(emitter, ZK_TYPE_USIZE, value);
        free(value);
        return result;
    }
    if (expression->reference_kind == ZK_REF_INTRINSIC &&
        expression->reference_index == ZK_INTR_ADDRESS) {
        value = emit_lvalue(expression->arguments[0]);
        if (value != NULL) buffer_add(&call, "((uintptr_t)&%s)", value);
        free(value);
    } else {
        if (expression->left) {
            char *pointer = emit_value(emitter, expression->left);
            if (!pointer) { emitter->output.failed = 1; return NULL; }
            const ZKFunction *signature = &emitter->program->functions[expression->reference_index];
            indentation(emitter);
            buffer_add(&emitter->output, "if (!(%s)) zk_trap(\"null function pointer\");\n", pointer);
            buffer_add(&call, "((%s (*)(", c_type(signature->return_type));
            emit_parameters(&call, emitter->program, signature);
            buffer_add(&call, "))(uintptr_t)(%s))", pointer);
            free(pointer);
        }
        arguments = (char **)calloc(expression->argument_count ? expression->argument_count : 1,
                                    sizeof(*arguments));
        if (arguments == NULL) { free(call.data); emitter->output.failed = 1; return NULL; }
        for (index = 0; index < expression->argument_count; index++) {
            arguments[index] = emit_value(emitter, expression->arguments[index]);
            if (arguments[index] == NULL) { call.failed = 1; break; }
        }
        if (index != expression->argument_count) goto done;
        const ZKFunction *callee = NULL;
        if (expression->reference_kind == ZK_REF_FUNCTION) {
            callee = &emitter->program->functions[expression->reference_index];
            if (!expression->left) emit_function_name(&call, emitter->program, expression->reference_index);
            buffer_add(&call, "(");
        } else if (expression->reference_index < sizeof(intrinsics) / sizeof(intrinsics[0]))
            buffer_add(&call, "%s(", intrinsics[expression->reference_index].c_name);
        else {
            size_t operation = expression->reference_index;
            if (operation == ZK_INTR_BITS_NOT)
                buffer_add(&call, "((%s)(~((uint64_t)(%s))))", c_type(expression->type), arguments[0]);
            else if (operation == ZK_INTR_BITS_LEFT || operation == ZK_INTR_BITS_RIGHT)
                buffer_add(&call, "z_%s_%u(%s, %s)",
                           operation == ZK_INTR_BITS_LEFT ? "shl" : "shr",
                           (unsigned)expression->type, arguments[0], arguments[1]);
            else buffer_add(&call, "((%s)(((uint64_t)(%s)) %s ((uint64_t)(%s))))",
                            c_type(expression->type), arguments[0],
                            operation == ZK_INTR_BITS_AND ? "&" : operation == ZK_INTR_BITS_OR ? "|" : "^",
                            arguments[1]);
            goto completed;
        }
        for (index = 0; index < expression->argument_count; index++) {
            const ZKParameter *p = callee ? &callee->parameters[index] : NULL;
            if (index) buffer_add(&call, ", ");
            if (p && p->kind == ZK_BUFFER) buffer_add(&call, "(void *)(uintptr_t)");
            if (p && p->kind == ZK_OUT) buffer_add(&call, "(%s *)(uintptr_t)", c_type(p->pointee));
            buffer_add(&call, "%s", arguments[index]);
        }
        buffer_add(&call, ")");
    }
completed:
    if (expression->type == ZK_TYPE_VOID) {
        indentation(emitter);
        buffer_add(&emitter->output, "%s;\n", call.data == NULL ? "" : call.data);
        result = format_text("");
    } else result = temporary(emitter, expression->type, call.data);
done:
    if (arguments != NULL) {
        for (index = 0; index < expression->argument_count; index++) free(arguments[index]);
        free(arguments);
    }
    if (call.failed || result == NULL) emitter->output.failed = 1;
    free(call.data);
    return result;
}

static char *emit_value(ZKEmitter *emitter, const ZKExpr *expression) {
    char *left = NULL, *right = NULL, *value = NULL, *result = NULL;
    if (emitter->output.failed) return NULL;
    if (expression->is_constant) {
        result = constant_c(expression->type, expression->constant_bits);
        if (result == NULL) emitter->output.failed = 1;
        return result;
    }
    switch (expression->kind) {
        case ZK_EXPR_STRING:
            result = literal_c(expression->text, 0);
            break;
        case ZK_EXPR_NAME:
            /* Snapshot reads before later operand/argument calls. C alone does
             * not specify their evaluation order, but the Z# frontend does. */
            value = emit_lvalue(expression);
            result = temporary(emitter, expression->type, value);
            break;
        case ZK_EXPR_CALL:
            return emit_call(emitter, expression);
        case ZK_EXPR_CALLBACK: {
            const char *symbol = emitter->program->functions[expression->reference_index].symbol;
            result = symbol ? format_text("&%s", symbol) : format_text("&z_f_%zu", expression->reference_index);
            break;
        }
        case ZK_EXPR_CAST:
            left = emit_value(emitter, expression->left);
            if (left != NULL) value = format_text("((%s)(%s))", c_type(expression->type), left);
            result = temporary(emitter, expression->type, value);
            break;
        case ZK_EXPR_UNARY:
            left = emit_value(emitter, expression->left);
            if (left != NULL) {
                if (!strcmp(expression->text, "not") || !strcmp(expression->text, "!"))
                    value = format_text("(!(%s))", left);
                else if (!strcmp(expression->text, "-"))
                    value = format_text("((%s)(UINT64_C(0) - ((uint64_t)(%s))))", c_type(expression->type), left);
                else value = format_text("((%s)(%s))", c_type(expression->type), left);
            }
            result = temporary(emitter, expression->type, value);
            break;
        case ZK_EXPR_BINARY:
            left = emit_value(emitter, expression->left);
            right = emit_value(emitter, expression->right);
            if (left == NULL || right == NULL) break;
            if (!strcmp(expression->text, "/") || !strcmp(expression->text, "%"))
                value = format_text("z_%s_%u(%s, %s)",
                                    !strcmp(expression->text, "/") ? "div" : "rem",
                                    (unsigned)expression->cast_type, left, right);
            else if (!strcmp(expression->text, "+") || !strcmp(expression->text, "-") ||
                     !strcmp(expression->text, "*"))
                value = format_text("((%s)(((uint64_t)(%s)) %s ((uint64_t)(%s))))",
                                    c_type(expression->type), left, expression->text, right);
            else if (!strcmp(expression->text, "and") || !strcmp(expression->text, "or") ||
                     !strcmp(expression->text, "&&") || !strcmp(expression->text, "||"))
                value = format_text("((%s) %s (%s))", left,
                    !strcmp(expression->text, "and") || !strcmp(expression->text, "&&") ? "&&" : "||", right);
            else value = format_text("(((%s)(%s)) %s ((%s)(%s)))",
                                    c_type(expression->cast_type), left, expression->text,
                                    c_type(expression->cast_type), right);
            result = temporary(emitter, expression->type, value);
            break;
        default:
            emitter->output.failed = 1;
            break;
    }
    free(left);
    free(right);
    free(value);
    if (result == NULL) emitter->output.failed = 1;
    return result;
}

static void emit_statements(ZKEmitter *emitter, const ZKStmt *statement,
                             ZKType return_type) {
    for (; statement != NULL && !emitter->output.failed; statement = statement->next) {
        char *value = NULL, *target = NULL;
        switch (statement->kind) {
            case ZK_STMT_DECLARE:
                value = statement->expression ? emit_value(emitter, statement->expression) :
                                                constant_c(statement->declared_type, 0);
                if (value == NULL) { emitter->output.failed = 1; break; }
                indentation(emitter);
                buffer_add(&emitter->output, "%s z_l_%zu = %s;\n", c_type(statement->declared_type),
                           statement->local_index, value ? value : "0");
                indentation(emitter);
                buffer_add(&emitter->output, "(void)z_l_%zu;\n", statement->local_index);
                break;
            case ZK_STMT_ASSIGN:
                value = emit_value(emitter, statement->expression);
                target = emit_lvalue(statement->target);
                if (value == NULL || target == NULL) { emitter->output.failed = 1; break; }
                indentation(emitter);
                buffer_add(&emitter->output, "%s = %s;\n", target ? target : "", value ? value : "0");
                break;
            case ZK_STMT_EXPRESSION:
                value = emit_value(emitter, statement->expression);
                if (statement->expression->type != ZK_TYPE_VOID) {
                    indentation(emitter);
                    buffer_add(&emitter->output, "(void)(%s);\n", value ? value : "0");
                }
                break;
            case ZK_STMT_RETURN:
                if (statement->expression != NULL) value = emit_value(emitter, statement->expression);
                indentation(emitter);
                if (statement->expression != NULL)
                    buffer_add(&emitter->output, "return (%s)(%s);\n", c_type(return_type), value ? value : "0");
                else buffer_add(&emitter->output, "return;\n");
                break;
            case ZK_STMT_IF:
                value = emit_value(emitter, statement->expression);
                indentation(emitter);
                buffer_add(&emitter->output, "if (%s) {\n", value ? value : "false");
                emitter->indent++;
                emit_statements(emitter, statement->body, return_type);
                emitter->indent--;
                indentation(emitter);
                buffer_add(&emitter->output, "} else {\n");
                emitter->indent++;
                if (statement->has_else) emit_statements(emitter, statement->else_body, return_type);
                else {
                    indentation(emitter);
                    buffer_add(&emitter->output, "return;\n");
                }
                emitter->indent--;
                indentation(emitter);
                buffer_add(&emitter->output, "}\n");
                break;
            case ZK_STMT_LOOP:
                indentation(emitter);
                buffer_add(&emitter->output, "for (;;) {\n");
                emitter->indent++;
                if (statement->expression != NULL) {
                    value = emit_value(emitter, statement->expression);
                    indentation(emitter);
                    buffer_add(&emitter->output, "if (!(%s)) break;\n", value ? value : "false");
                }
                emit_statements(emitter, statement->body, return_type);
                emitter->indent--;
                indentation(emitter);
                buffer_add(&emitter->output, "}\n");
                break;
            case ZK_STMT_BREAK:
            case ZK_STMT_CONTINUE:
                indentation(emitter);
                buffer_add(&emitter->output, "%s;\n", statement->kind == ZK_STMT_BREAK ? "break" : "continue");
                break;
            case ZK_STMT_BLOCK:
                indentation(emitter);
                buffer_add(&emitter->output, "{\n");
                emitter->indent++;
                emit_statements(emitter, statement->body, return_type);
                emitter->indent--;
                indentation(emitter);
                buffer_add(&emitter->output, "}\n");
                break;
        }
        free(value);
        free(target);
    }
}

static void emit_math_helpers(ZKBuffer *buffer) {
    for (ZKType type = ZK_TYPE_U8; type <= ZK_TYPE_ISIZE; type++) {
        char *minimum = signed_type(type) ? constant_c(type, UINT64_C(1) << (type_width(type) - 1)) : NULL;
        if (signed_type(type) && minimum == NULL) { buffer->failed = 1; return; }
        for (unsigned remainder = 0; remainder < 2; remainder++) {
            buffer_add(buffer, "static __attribute__((unused)) %s z_%s_%u(%s a, %s b) {\n",
                       c_type(type), remainder ? "rem" : "div", (unsigned)type, c_type(type), c_type(type));
            buffer_add(buffer, "    if (b == 0) zk_trap(\"integer division by zero\");\n");
            if (minimum != NULL)
                buffer_add(buffer, "    if (a == %s && b == -1) zk_trap(\"signed division overflow\");\n", minimum);
            buffer_add(buffer, "    return (%s)(a %s b);\n}\n", c_type(type), remainder ? "%" : "/");
        }
        if (!signed_type(type)) {
            for (unsigned right = 0; right < 2; right++)
                buffer_add(buffer,
                    "static __attribute__((unused)) %s z_%s_%u(%s a, uintptr_t b) {\n"
                    "    if (b >= %u) zk_trap(\"shift count out of range\");\n"
                    "    return (%s)(((uint64_t)a) %s b);\n}\n",
                    c_type(type), right ? "shr" : "shl", (unsigned)type, c_type(type),
                    type_width(type), c_type(type), right ? ">>" : "<<");
        }
        free(minimum);
    }
}

static void emit_parameters(ZKBuffer *buffer, const ZKProgram *program, const ZKFunction *function) {
    if (function->parameter_count == 0) buffer_add(buffer, "void");
    for (size_t i = 0; i < function->parameter_count; i++) {
        const ZKParameter *p = &function->parameters[i];
        if (i) buffer_add(buffer, ", ");
        if (p->kind == ZK_CALLBACK) {
            const ZKFunction *callback = &program->functions[p->callback_index];
            buffer_add(buffer, "%s (*z_cb_%zu)(", c_type(callback->return_type), i);
            emit_parameters(buffer, program, callback);
            buffer_add(buffer, ")");
        } else if (p->kind == ZK_BUFFER || p->kind == ZK_OUT) {
            buffer_add(buffer, "%s *z_p_%zu", p->kind == ZK_BUFFER ? "void" : c_type(p->pointee), i);
        } else buffer_add(buffer, "%s z_l_%zu", c_type(p->type), i);
    }
}

static void emit_signature(ZKBuffer *buffer, const ZKProgram *program, size_t index) {
    const ZKFunction *function = &program->functions[index];
    if (function->imported) buffer_add(buffer, "extern ");
    else if (!function->symbol) buffer_add(buffer, "static __attribute__((unused)) ");
    buffer_add(buffer, "%s ", c_type(function->return_type));
    emit_function_name(buffer, program, index);
    buffer_add(buffer, "(");
    emit_parameters(buffer, program, function);
    buffer_add(buffer, ")");
}

static void emit_layouts(ZKBuffer *output, const ZKProgram *program) {
    for (size_t i = 0; i < program->record_count; ++i) {
        const ZKRecord *r = &program->records[i];
        buffer_add(output, "struct __attribute__((%saligned(%zu))) z_record_%zu {\n",
                   r->packed ? "packed, " : "", r->alignment, i);
        for (size_t j = 0; j < r->field_count; ++j) {
            const ZKField *f = &r->fields[j];
            buffer_add(output, "    %s f_%zu", c_type(f->type), j);
            if (f->count > 1) buffer_add(output, "[%zu]", f->count);
            buffer_add(output, ";\n");
        }
        buffer_add(output, "};\n_Static_assert(sizeof(struct z_record_%zu) == %zu && "
            "_Alignof(struct z_record_%zu) == %zu, \"kernel record layout mismatch\");\n",
            i, r->size, i, r->alignment);
        for (size_t j = 0; j < r->field_count; ++j)
            buffer_add(output, "_Static_assert(offsetof(struct z_record_%zu, f_%zu) == %zu,"
                       " \"kernel field offset mismatch\");\n", i, j, r->fields[j].offset);
    }
    for (size_t i = 0; i < program->storage_count; ++i) {
        const ZKStorage *s = &program->storage[i];
        buffer_add(output, "static __attribute__((unused, aligned(%zu))) uint8_t z_storage_%zu[%zu];\n",
                   s->alignment, i, s->stride * s->count);
    }
    buffer_add(output, "static inline __attribute__((unused)) uintptr_t z_slice(uintptr_t base, "
        "uintptr_t count, uintptr_t index, uintptr_t stride, uintptr_t alignment) {\n"
        "    if (!base || base %% alignment || index >= count || count > (UINTPTR_MAX - base) / stride)\n"
        "        zk_trap(\"invalid kernel slice or index\");\n"
        "    return base + index * stride;\n}\n");
}

static int emit_program(ZKContext *context, size_t entry_index, char **output) {
    ZKProgram *program = context->program;
    ZKEmitter emitter = {.program = program};
    buffer_add(&emitter.output,
        "/* Generated from executable Z# type.script sources for the freestanding kernel target. */\n"
        "#include \"zsharp_kernel_runtime.h\"\n"
        "_Static_assert(sizeof(uintptr_t) == 8, \"Z# kernel target must be 64-bit\");\n"
        "_Static_assert(INT64_MIN == (-INT64_C(9223372036854775807) - 1), \"two's complement required\");\n\n");
    emit_layouts(&emitter.output, program);
    emit_math_helpers(&emitter.output);
    for (size_t index = 0; index < program->global_count; index++) {
        ZKGlobal *global = &program->globals[index];
        char *value = constant_c(global->type, global->initializer
            ? convert_bits(global->initializer->constant_bits, global->initializer->type, global->type) : 0);
        if (value == NULL) emitter.output.failed = 1;
        buffer_add(&emitter.output, "static __attribute__((unused)) %s z_g_%zu = %s;\n",
                   c_type(global->type), index, value ? value : "0");
        free(value);
    }
    buffer_add(&emitter.output, "\n");
    for (size_t index = 0; index < program->function_count; index++) {
        emit_signature(&emitter.output, program, index);
        buffer_add(&emitter.output, ";\n");
    }
    for (size_t index = 0; index < program->function_count; index++) {
        ZKFunction *function = &program->functions[index];
        if (function->imported) continue;
        emitter.next_temporary = 0;
        emit_signature(&emitter.output, program, index);
        buffer_add(&emitter.output, " {\n");
        emitter.indent = 1;
        for (size_t parameter = 0; parameter < function->parameter_count; parameter++) {
            if (function->parameters[parameter].kind != ZK_VALUE)
                buffer_add(&emitter.output, "    uintptr_t z_l_%zu = (uintptr_t)z_p_%zu;\n", parameter, parameter);
            buffer_add(&emitter.output, "    (void)z_l_%zu;\n", parameter);
        }
        emit_statements(&emitter, function->body, function->return_type);
        if (function->return_type == ZK_TYPE_VOID) buffer_add(&emitter.output, "    return;\n");
        buffer_add(&emitter.output, "}\n\n");
    }
    if (entry_index != SIZE_MAX) {
        buffer_add(&emitter.output, "void zsharp_kernel_main(void) {\n    ");
        emit_function_name(&emitter.output, program, entry_index);
        buffer_add(&emitter.output, "();\n}\n");
    }
    if (emitter.output.failed) {
        free(emitter.output.data);
        return fail_at(context, (ZKLocation){0, 1, 1}, "out of memory generating freestanding C");
    }
    *output = emitter.output.data;
    return 1;
}

int zsharp_kernel_emit_c(const ZSharpKernelSource *sources, size_t source_count,
                         const char *entry, char **c_source,
                         ZSharpDiagnostic *diagnostic) {
    ZKProgram program = {0};
    ZKContext context = {0};
    size_t entry_index = SIZE_MAX;
    int ok = 0;
    if (c_source != NULL) *c_source = NULL;
    if (diagnostic != NULL) memset(diagnostic, 0, sizeof(*diagnostic));
    context.program = &program;
    context.diagnostic = diagnostic;
    program.sources = sources;
    program.source_count = source_count;
    if (c_source == NULL || sources == NULL || source_count == 0 || source_count > ZK_MAX_SOURCES)
        return fail_at(&context, (ZKLocation){0, 1, 1}, "kernel compilation requires 1..%u source modules", ZK_MAX_SOURCES);
    for (size_t index = 0; index < source_count; index++)
        if (sources[index].source == NULL || sources[index].module_name == NULL ||
            sources[index].source_name == NULL)
            return fail_at(&context, (ZKLocation){index, 1, 1}, "kernel source descriptors must be complete");
    if (!zsharp_kernel_parse(sources, source_count, &program, diagnostic)) goto done;
    if (!check_program(&context, entry, &entry_index)) goto done;
    ok = emit_program(&context, entry_index, c_source);
done:
    free(context.bindings);
    zsharp_kernel_program_free(&program);
    return ok;
}
