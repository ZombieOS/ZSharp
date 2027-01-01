#ifndef ZSHARP_UPDATE_VERSION_H
#define ZSHARP_UPDATE_VERSION_H

#include <ctype.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define ZSHARP_UPDATE_VERSION_CAPACITY 64

typedef struct {
    uint32_t parts[4];
    uint32_t beta;
    uint32_t revision;
} ZSharpReleaseVersion;

typedef struct {
    char latest[ZSHARP_UPDATE_VERSION_CAPACITY];
    char display[ZSHARP_UPDATE_VERSION_CAPACITY];
    ZSharpReleaseVersion latest_version;
    ZSharpReleaseVersion display_version;
} ZSharpUpdateRelease;

static inline int zsharp_release_digits(const char **cursor, uint32_t *value) {
    const char *begin = *cursor;
    uint32_t result = 0;
    while (**cursor >= '0' && **cursor <= '9') {
        const uint32_t digit = (uint32_t)(**cursor - '0');
        if (result > (UINT32_MAX - digit) / 10) return 0;
        result = result * 10 + digit;
        (*cursor)++;
    }
    *value = result;
    return *cursor != begin;
}

static inline int zsharp_release_version(const char *text,
                                         ZSharpReleaseVersion *version) {
    if (text == NULL || strlen(text) >= ZSHARP_UPDATE_VERSION_CAPACITY) return 0;
    for (size_t i = 0; i < 4; ++i) {
        if (!zsharp_release_digits(&text, &version->parts[i])) return 0;
        if (i < 3 && *text++ != '.') return 0;
    }
    version->beta = 0;
    version->revision = 0;
    if (*text == '\0') return 1;
    if (strncmp(text, "-beta", 5) != 0) return 0;
    text += 5;
    if (*text < '1' || *text > '9') return 0;
    if (!zsharp_release_digits(&text, &version->beta)) return 0;
    if (*text == '\0') return 1;
    if (*text++ != '.' || *text < '1' || *text > '9') return 0;
    return zsharp_release_digits(&text, &version->revision) && *text == '\0';
}

static inline int zsharp_release_compare(const ZSharpReleaseVersion *left,
                                         const ZSharpReleaseVersion *right) {
    for (size_t i = 0; i < 4; ++i) {
        if (left->parts[i] < right->parts[i]) return -1;
        if (left->parts[i] > right->parts[i]) return 1;
    }
    if (left->beta == right->beta)
        return (left->revision > right->revision) - (left->revision < right->revision);
    if (left->beta == 0) return 1;
    if (right->beta == 0) return -1;
    return left->beta < right->beta ? -1 : 1;
}

/* Version strings contain no escapes. Read only top-level version fields. */
static inline int zsharp_update_release(const char *manifest,
                                        ZSharpUpdateRelease *release) {
    unsigned depth = 0;
    int seen_latest = 0, seen_display = 0;
    for (const char *cursor = manifest; *cursor != '\0'; ++cursor) {
        if (*cursor == '{' || *cursor == '[') ++depth;
        else if (*cursor == '}' || *cursor == ']') {
            if (depth == 0) return 0;
            --depth;
        } else if (*cursor == '"') {
            const char *begin = ++cursor;
            while (*cursor != '\0' && *cursor != '"') {
                if (*cursor == '\\' && cursor[1] != '\0') ++cursor;
                ++cursor;
            }
            if (*cursor == '\0') return 0;
            if (depth != 1) continue;
            size_t length = (size_t)(cursor - begin);
            char *destination;
            int *seen;
            if (length == 13 && memcmp(begin, "latestVersion", length) == 0) {
                destination = release->latest;
                seen = &seen_latest;
            } else if (length == 14 && memcmp(begin, "releaseVersion", length) == 0) {
                destination = release->display;
                seen = &seen_display;
            } else continue;
            const char *value = cursor + 1;
            while (isspace((unsigned char)*value)) ++value;
            if (*value != ':') continue;
            if (*seen) return 0;
            ++value;
            while (isspace((unsigned char)*value)) ++value;
            if (*value != '"') return 0;
            begin = ++value;
            const char *end = strchr(begin, '"');
            if (end == NULL) return 0;
            length = (size_t)(end - begin);
            if (length == 0 || length >= ZSHARP_UPDATE_VERSION_CAPACITY) return 0;
            memcpy(destination, begin, length);
            destination[length] = '\0';
            *seen = 1;
            cursor = end;
        }
    }
    if (depth != 0 || !seen_latest ||
        !zsharp_release_version(release->latest, &release->latest_version))
        return 0;
    if (!seen_display) strcpy(release->display, release->latest);
    return zsharp_release_version(release->display, &release->display_version);
}

static inline int zsharp_update_compare(const ZSharpUpdateRelease *release,
                                        const ZSharpReleaseVersion *installed) {
    /* Existing Gen 2 beta installations use a numeric transition counter. */
    const int legacy = installed->beta == 0 && installed->parts[0] == 1 &&
                       installed->parts[1] == 99 && installed->parts[2] == 0;
    const ZSharpReleaseVersion *latest =
        !legacy && release->display_version.beta != 0
        ? &release->display_version : &release->latest_version;
    return zsharp_release_compare(latest, installed);
}

#endif
