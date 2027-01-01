#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif
#include "cli_fs.h"
#include "language/hash.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define seek64 _fseeki64
#else
#define seek64 fseeko
#endif

/* Classic ZIP, stored members only. Keep a single input open while streaming
 * each payload, then patch the local header from the bytes actually written. */
typedef struct {
    char *path;
    const char *name;
    uint32_t offset, size, crc;
    uint16_t length, flags;
} Member;

typedef struct { Member *items; size_t count; } Archive;

static int put16(FILE *file, unsigned n) {
    return fputc(n & 255, file) != EOF && fputc((n >> 8) & 255, file) != EOF;
}

static int put32(FILE *file, uint32_t n) {
    return put16(file, n) && put16(file, n >> 16);
}

static int header(FILE *file, const Member *m, int central) {
    /* DOS 1980-01-01 00:00:00. Creator Unix, regular file with mode 0644. */
    return put32(file, central ? 0x02014b50 : 0x04034b50) &&
        (!central || put16(file, 0x0314)) && put16(file, 20) && put16(file, m->flags) &&
        put16(file, 0) && put16(file, 0) && put16(file, 33) && put32(file, m->crc) &&
        put32(file, m->size) && put32(file, m->size) && put16(file, m->length) && put16(file, 0) &&
        (!central || (put16(file, 0) && put16(file, 0) && put16(file, 0) &&
                      put32(file, 0x81a40000u) && put32(file, m->offset))) &&
        fwrite(m->name, 1, m->length, file) == m->length;
}

static int stream_zip(FILE *out, void *context) {
    Archive *archive = context;
    unsigned char block[32768];
    uint64_t pos = 0;
    for (size_t i = 0; i < archive->count; ++i) {
        Member *m = &archive->items[i];
        m->offset = (uint32_t)pos;
        if (!header(out, m, 0)) return 0;
        pos += 30 + m->length;
        FILE *input = zsharp_cli_open_binary(m->path, 0);
        if (!input) return 0;
        size_t n;
        while ((n = fread(block, 1, sizeof(block), input))) {
            pos += n;
            if (pos >= UINT32_MAX || fwrite(block, 1, n, out) != n) {
                fclose(input);
                return 0;
            }
            m->size += (uint32_t)n;
            m->crc = zsharp_crc32_update(m->crc, block, n);
        }
        int ok = feof(input) && !ferror(input);
        if (fclose(input) || !ok || pos >= UINT32_MAX ||
            seek64(out, m->offset, SEEK_SET) || !header(out, m, 0) ||
            seek64(out, (int64_t)pos, SEEK_SET)) return 0;
    }
    uint32_t central = (uint32_t)pos;
    for (size_t i = 0; i < archive->count; ++i) {
        Member *m = &archive->items[i];
        pos += 46 + m->length;
        if (pos + 22 >= UINT32_MAX || !header(out, m, 1)) return 0;
    }
    return put32(out, 0x06054b50) && put32(out, 0) && put16(out, (unsigned)archive->count) &&
        put16(out, (unsigned)archive->count) && put32(out, (uint32_t)pos - central) &&
        put32(out, central) && put16(out, 0);
}

static int compare_member(const void *a, const void *b) {
    return strcmp((*(const Member *const *)a)->name, (*(const Member *const *)b)->name);
}

int zsharp_cli_store_zip(const char *cwd, const char *output, char *const *files, size_t count,
                         char *error, size_t size) {
    char *target = NULL;
    int status, ok = 0;
    if (!output || !*output || count >= UINT16_MAX) {
        snprintf(error, size, "FS.storeZip: expected a filename and fewer than 65535 files");
        return 0;
    }
    if (!zsharp_cli_fs("Path.absolute", cwd, output, NULL, &target, &status, error, size)) return 0;
    Archive archive = {calloc(count ? count : 1, sizeof(Member)), count};
    Member **ordered = calloc(count ? count : 1, sizeof(*ordered));
    if (!archive.items || !ordered) {
        snprintf(error, size, "FS.storeZip: out of memory");
        goto done;
    }
    for (size_t i = 0; i < count; ++i) {
        Member *m = ordered[i] = &archive.items[i];
        if (!zsharp_cli_fs("Path.absolute", cwd, files[i], NULL, &m->path, &status, error, size)) goto done;
#ifdef _WIN32
        const char *leaf = strrchr(m->path, '\\');
        int same = !_stricmp(m->path, target);
#else
        const char *leaf = strrchr(m->path, '/');
        int same = !strcmp(m->path, target);
#endif
        m->name = leaf ? leaf + 1 : m->path;
        size_t length = strlen(m->name);
        if (same || !*files[i] || !length || length > UINT16_MAX || !strcmp(m->name, ".") ||
            !strcmp(m->name, "..") || strpbrk(m->name, "\\/:")) {
            snprintf(error, size, "FS.storeZip: unsafe, oversized or self-referencing input");
            goto done;
        }
        m->length = (uint16_t)length;
        for (size_t j = 0; j < length; ++j)
            if ((unsigned char)m->name[j] >= 128) m->flags = 0x800;
    }
    qsort(ordered, count, sizeof(*ordered), compare_member);
    for (size_t i = 1; i < count; ++i)
        if (!strcmp(ordered[i - 1]->name, ordered[i]->name)) {
            snprintf(error, size, "FS.storeZip: duplicate filename '%s'", ordered[i]->name);
            goto done;
        }
    ok = zsharp_cli_replace(target, stream_zip, &archive);
    if (!ok) snprintf(error, size, "FS.storeZip: check regular input files, output permissions and classic ZIP limits");
done:
    if (archive.items) for (size_t i = 0; i < count; ++i) free(archive.items[i].path);
    free(archive.items);
    free(ordered);
    free(target);
    return ok;
}
