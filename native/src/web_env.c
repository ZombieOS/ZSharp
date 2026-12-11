#include "web_env.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#define DOTENV_LIMIT (256u * 1024u)

static int name_start(char c) {
    return c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int name_char(char c) {
    return name_start(c) || (c >= '0' && c <= '9');
}

static char *copy_text(const char *value) {
    size_t length = strlen(value) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, value, length);
    return copy;
}

static char *skip_space(char *p) {
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

static int read_value(char *p, char **value) {
    char *end, *out;
    p = skip_space(p);
    *value = p;
    if (*p == '\'' || *p == '"') {
        char quote = *p++;
        *value = out = p;
        while (*p && *p != quote) {
            char c = *p++;
            if (quote == '"' && c == '\\') {
                if (*p == '\0') return 0;
                switch (*p) {
                    case 'n': c = '\n'; ++p; break;
                    case 'r': c = '\r'; ++p; break;
                    case 't': c = '\t'; ++p; break;
                    case '\\': case '"': c = *p++; break;
                    default: break;
                }
            }
            *out++ = c;
        }
        if (*p++ != quote) return 0;
        *out = '\0';
        p = skip_space(p);
        return *p == '\0' || *p == '#';
    }
    for (end = p; *end; ++end) {
        if (*end == '#' && (end == p || end[-1] == ' ' || end[-1] == '\t')) break;
    }
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) --end;
    *end = '\0';
    return 1;
}

static int parse_env(char *data, const char *name, char **value,
                     char *error, size_t error_size) {
    size_t line = 0;
    if (strlen(data) >= 3 && memcmp(data, "\xef\xbb\xbf", 3) == 0) data += 3;
    while (*data) {
        char *p = data, *end = strchr(p, '\n'), *key, *key_end, *item;
        ++line;
        if (end) {
            *end = '\0';
            data = end + 1;
        } else {
            end = p + strlen(p);
            data = end;
        }
        if (end > p && end[-1] == '\r') end[-1] = '\0';
        p = skip_space(p);
        if (*p == '\0' || *p == '#') continue;
        if (strncmp(p, "export", 6) == 0 && (p[6] == ' ' || p[6] == '\t'))
            p = skip_space(p + 6);
        if (!name_start(*p)) goto malformed;
        key = p++;
        while (name_char(*p)) ++p;
        key_end = p;
        p = skip_space(p);
        if (*p != '=' || !read_value(p + 1, &item)) goto malformed;
        *key_end = '\0';
        if (strcmp(key, name) == 0) {
            char *copy = copy_text(item);
            if (!copy) {
                snprintf(error, error_size, "out of memory reading dotenv");
                return 0;
            }
            free(*value);
            *value = copy;
        }
    }
    return 1;
malformed:
    snprintf(error, error_size, "invalid dotenv assignment on line %zu", line);
    return 0;
}

int zsharp_env_get(const char *root, const char *name, const char *file,
                   char **value, char *error, size_t error_size) {
    char path[4096], *contents;
    const char *environment, *base;
    size_t size;
    int length, ok;
    FILE *stream;
    *value = NULL;
    if (!name || !name_start(*name) || name[strspn(name,
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789")]) {
        snprintf(error, error_size, "ENV expects an environment variable name");
        return 0;
    }
    if (file) {
        base = strrchr(file, '/');
        base = base ? base + 1 : file;
        if (!root || !*root || *file == '/' || strchr(file, '\\') ||
            strchr(file, ':') || strstr(file, "..") || !zsharp_dotenv_name(base)) {
            snprintf(error, error_size, "ENV expects a project-relative dotenv path");
            return 0;
        }
    }
    environment = getenv(name);
    if (environment) {
        *value = copy_text(environment);
        if (!*value) snprintf(error, error_size, "out of memory reading environment");
        return *value != NULL;
    }
    if (!file) return 1;
    length = snprintf(path, sizeof(path), "%s/%s", root, file);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        snprintf(error, error_size, "dotenv path is too long");
        return 0;
    }
    stream = fopen(path, "rb");
    if (!stream) {
        if (errno == ENOENT) return 1;
        snprintf(error, error_size, "could not open dotenv file");
        return 0;
    }
    contents = malloc(DOTENV_LIMIT + 2);
    if (!contents) {
        fclose(stream);
        snprintf(error, error_size, "out of memory reading dotenv");
        return 0;
    }
    size = fread(contents, 1, DOTENV_LIMIT + 1, stream);
    ok = !ferror(stream) && size <= DOTENV_LIMIT && !memchr(contents, 0, size);
    fclose(stream);
    contents[size] = '\0';
    if (ok) ok = parse_env(contents, name, value, error, error_size);
    else snprintf(error, error_size, "dotenv must be text of at most 256 KiB");
    free(contents);
    if (!ok) {
        free(*value);
        *value = NULL;
    }
    return ok;
}
