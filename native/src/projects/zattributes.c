#define _CRT_SECURE_NO_WARNINGS
#include "zattributes.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *skip_space(char *text) {
    while (isspace((unsigned char)*text)) text++;
    return text;
}

static int consume(char **cursor, const char *token) {
    char *start = skip_space(*cursor);
    size_t length = strlen(token);
    if (strncmp(start, token, length) != 0) return 0;
    *cursor = start + length;
    return 1;
}

static int safe_pattern(const char *pattern) {
    const char *part = pattern;
    if (*pattern == '!' || strchr(pattern, ':') != NULL) return 0;
    for (;;) {
        const char *end = strchr(part, '/');
        size_t length = end == NULL ? strlen(part) : (size_t)(end - part);
        if (length == 0 || (length == 1 && part[0] == '.') ||
            (length == 2 && memcmp(part, "..", 2) == 0)) return 0;
        if (end == NULL) return 1;
        part = end + 1;
    }
}

static int append_rule(ZSharpPackageIgnore *ignore, ZSharpIgnoreRule rule, const char *pattern,
                       size_t length, size_t line_number, char *error, size_t error_size) {
    if (ignore->count >= 10000) {
        snprintf(error, error_size, ".zattributes:%zu: more than 10000 attributes for one target",
                 line_number);
        return 0;
    }
    ZSharpIgnoreRule *resized = realloc(ignore->rules, (ignore->count + 1) * sizeof(*resized));
    if (resized != NULL) {
        ignore->rules = resized;
        rule.pattern = malloc(length + 1);
        if (rule.pattern != NULL) {
            memcpy(rule.pattern, pattern, length + 1);
            ignore->rules[ignore->count++] = rule;
            return 1;
        }
    }
    snprintf(error, error_size, "out of memory reading .zattributes");
    return 0;
}

static int parse_rule(ZSharpAttributes *attributes, char *line, size_t line_number,
                      char *error, size_t error_size) {
    char *pattern = skip_space(line);
    char *end = pattern;
    ZSharpIgnoreRule rule = {.rooted = 1};
    if (*pattern == '\0' || strncmp(pattern, "//", 2) == 0) return 1;

    while (*end != '\0' && !isspace((unsigned char)*end)) {
        if (*end == '\\' && end[1] != '\0') end++;
        end++;
    }
    char *cursor = end;
    unsigned targets = 0;
    if (!consume(&cursor, "zsharp-exclude-build") || !consume(&cursor, "=") ||
        !consume(&cursor, "(")) goto invalid;
    do {
        unsigned target;
        if (consume(&cursor, "SXR")) target = ZSHARP_BUILD_SXR;
        else if (consume(&cursor, "Android")) target = ZSHARP_BUILD_ANDROID;
        else goto invalid;
        if ((targets & target) != 0) goto invalid;
        targets |= target;
    } while (consume(&cursor, ","));
    if (!consume(&cursor, ")")) goto invalid;
    cursor = skip_space(cursor);
    if (*cursor != '\0' && strncmp(cursor, "//", 2) != 0) {
        snprintf(error, error_size, ".zattributes:%zu: unexpected text after build attribute",
                 line_number);
        return 0;
    }

    *end = '\0';
    if (*pattern == '/') pattern++;
    if (end > pattern && end[-1] == '/') {
        rule.directory = 1;
        *--end = '\0';
    }
    const size_t length = (size_t)(end - pattern);
    if (length > 4096 || !safe_pattern(pattern)) {
        snprintf(error, error_size, ".zattributes:%zu: expected a project-relative path pattern",
                 line_number);
        return 0;
    }
    return ((targets & ZSHARP_BUILD_SXR) == 0 ||
            append_rule(&attributes->sxr, rule, pattern, length, line_number, error, error_size)) &&
           ((targets & ZSHARP_BUILD_ANDROID) == 0 ||
            append_rule(&attributes->android, rule, pattern, length, line_number, error, error_size));

invalid:
    snprintf(error, error_size,
             ".zattributes:%zu: expected <path> zsharp-exclude-build=(SXR, Android) with one or both targets",
             line_number);
    return 0;
}

int zsharp_attributes_load(const char *root, ZSharpAttributes *attributes,
                           char *error, size_t error_size) {
    const char suffix[] = "/.zattributes";
    char *path = malloc(strlen(root) + sizeof(suffix));
    char *buffer = NULL;
    FILE *file = NULL;
    int ok = 0;
    memset(attributes, 0, sizeof(*attributes));
    if (path == NULL) goto memory;
    sprintf(path, "%s%s", root, suffix);
    file = fopen(path, "rb");
    const int open_error = errno;
    free(path);
    if (file == NULL) {
        if (open_error == ENOENT) return 1;
        snprintf(error, error_size, "could not read project .zattributes");
        return 0;
    }

    long length;
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        length > 1024 * 1024 || fseek(file, 0, SEEK_SET) != 0) {
        snprintf(error, error_size, ".zattributes must be readable and at most 1 MiB");
        goto done;
    }
    buffer = malloc((size_t)length + 1);
    if (buffer == NULL) goto memory;
    if (fread(buffer, 1, (size_t)length, file) != (size_t)length ||
        memchr(buffer, '\0', (size_t)length) != NULL) {
        snprintf(error, error_size, ".zattributes must be text without NUL bytes");
        goto done;
    }
    buffer[length] = '\0';
    char *line = buffer;
    if (length >= 3 && memcmp(line, "\xef\xbb\xbf", 3) == 0) line += 3;
    for (size_t number = 1; line != NULL; number++) {
        char *next = strchr(line, '\n');
        if (next != NULL) *next++ = '\0';
        if (!parse_rule(attributes, line, number, error, error_size)) goto done;
        line = next;
    }
    ok = 1;
    goto done;

memory:
    snprintf(error, error_size, "out of memory reading .zattributes");
done:
    if (file != NULL) fclose(file);
    free(buffer);
    if (!ok) zsharp_attributes_free(attributes);
    return ok;
}

void zsharp_attributes_free(ZSharpAttributes *attributes) {
    zsharp_package_ignore_free(&attributes->sxr);
    zsharp_package_ignore_free(&attributes->android);
}

int zsharp_attributes_excludes(const ZSharpAttributes *attributes,
                               const char *relative, int directory, unsigned target) {
    if (target == ZSHARP_BUILD_SXR)
        return zsharp_package_ignore_match(&attributes->sxr, relative, directory);
    if (target == ZSHARP_BUILD_ANDROID)
        return zsharp_package_ignore_match(&attributes->android, relative, directory);
    return 0;
}
