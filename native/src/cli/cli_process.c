#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "cli_process.h"
#include "cli_fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#endif

#ifdef _WIN32
/* Quote UTF-8 arguments using the Windows C runtime's backslash rules. No
 * command shell is involved, including for spaces, quotes and metacharacters. */
wchar_t *zsharp_windows_command(const char *const *argv) {
    WCHAR *command = calloc(32768, sizeof(WCHAR));
    size_t at = 0, argument;
    if (!command) return NULL;
    for (argument = 0; argv[argument]; ++argument) {
        int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, argv[argument], -1, NULL, 0);
        WCHAR *wide = length ? malloc((size_t)length * sizeof(WCHAR)) : NULL;
        size_t i = 0;
        if (!wide || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, argv[argument], -1, wide, length)) { free(wide); free(command); return NULL; }
        if (at + 4 >= 32768) { free(wide); free(command); return NULL; }
        if (argument) command[at++] = L' ';
        command[at++] = L'"';
        while (wide[i]) {
            size_t slashes = 0;
            while (wide[i] == L'\\') { ++slashes; ++i; }
            if (at + slashes * 2 + 4 >= 32768) { free(wide); free(command); return NULL; }
            if (wide[i] == L'"' || !wide[i]) {
                size_t count = slashes * 2 + (wide[i] == L'"');
                while (count--) command[at++] = L'\\';
            } else while (slashes--) command[at++] = L'\\';
            if (wide[i]) command[at++] = wide[i++];
        }
        free(wide);
        if (at + 3 >= 32768) { free(command); return NULL; }
        command[at++] = L'"'; command[at] = 0;
    }
    return command;
}

static WCHAR *wide_arg(const char *text) {
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    WCHAR *out = size ? malloc((size_t)size * sizeof(*out)) : NULL;
    if (out && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, size)) {
        free(out);
        return NULL;
    }
    return out;
}

static int env_compare(const void *left, const void *right) {
    const WCHAR *a = *(const WCHAR *const *)left, *b = *(const WCHAR *const *)right;
    return CompareStringOrdinal(a, -1, b, -1, TRUE) - CSTR_EQUAL;
}

/* Build a child-only, sorted Unicode environment. Keep drive-specific
 * variables (=C:=...) and compare ordinary variable names case-insensitively. */
static WCHAR *child_environment(char *const *values, size_t count) {
    WCHAR *base = GetEnvironmentStringsW(), *block = NULL;
    if (!base) return NULL;
    size_t entries = 0, used = 0, length = 1;
    for (WCHAR *p = base; *p; p += wcslen(p) + 1) ++entries;
    WCHAR **items = calloc(entries + 2 * count, sizeof(*items));
    if (!items) { FreeEnvironmentStringsW(base); return NULL; }
    for (size_t i = 0; i < count; ++i) {
        items[entries + count + i] = items[i] = wide_arg(values[i]);
        if (!items[i]) goto done;
    }
    used = count;
    for (WCHAR *p = base; *p; p += wcslen(p) + 1) {
        WCHAR *eq = wcschr(p, L'=');
        size_t i = 0;
        if (eq && eq != p) for (; i < count; ++i) {
            int n = (int)(eq - p);
            if (wcschr(items[i], L'=') - items[i] == n &&
                CompareStringOrdinal(p, n, items[i], n, TRUE) == CSTR_EQUAL) break;
        }
        if (!eq || eq == p || i == count) items[used++] = p;
    }
    for (size_t i = 0; i < used; ++i) length += wcslen(items[i]) + 1;
    block = calloc(length, sizeof(*block));
    if (block) {
        WCHAR *cursor = block;
        qsort(items, used, sizeof(*items), env_compare);
        for (size_t i = 0; i < used; ++i) {
            size_t n = wcslen(items[i]) + 1;
            memcpy(cursor, items[i], n * sizeof(*cursor));
            cursor += n;
        }
    }
done:
    for (size_t i = 0; i < count; ++i) free(items[entries + count + i]);
    FreeEnvironmentStringsW(base);
    free(items);
    return block;
}

static int run_child(const char *cwd, const char **argv, char *const *env, size_t n,
                     unsigned long *code, char *error, size_t size) {
    WCHAR *line = zsharp_windows_command(argv), *dir = wide_arg(cwd);
    WCHAR *vars = n ? child_environment(env, n) : NULL;
    int ok = 0;
    if (!line || !dir || (n && !vars)) {
        snprintf(error, size, "CLI: invalid or too long child command or environment");
        goto done;
    }
    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION process = {0};
    startup.cb = sizeof(startup);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_UNICODE_ENVIRONMENT,
                        vars, dir, &startup, &process)) {
        snprintf(error, size, "CLI: could not start child process (Windows error %lu)", GetLastError());
        goto done;
    }
    CloseHandle(process.hThread);
    ok = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
         GetExitCodeProcess(process.hProcess, code);
    if (!ok) snprintf(error, size, "CLI: could not collect child exit status");
    CloseHandle(process.hProcess);
done:
    free(vars);
    free(line);
    free(dir);
    return ok;
}
#else
#include <errno.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;

static int run_child(const char *cwd, const char **argv, char *const *env, size_t n,
                     unsigned long *code, char *error, size_t size) {
    size_t existing = 0, used = 0;
    while (environ && environ[existing]) ++existing;
    char **merged = calloc(existing + n + 1, sizeof(*merged));
    if (!merged) { snprintf(error, size, "CLI: out of memory preparing environment"); return 0; }
    for (size_t i = 0; i < existing; ++i) {
        size_t j = 0;
        for (; j < n; ++j) {
            size_t length = (size_t)(strchr(env[j], '=') - env[j]) + 1;
            if (!strncmp(environ[i], env[j], length)) break;
        }
        if (j == n) merged[used++] = environ[i];
    }
    for (size_t i = 0; i < n; ++i) merged[used++] = env[i];
    pid_t pid;
    posix_spawn_file_actions_t actions;
    int rc = posix_spawn_file_actions_init(&actions);
    if (!rc) {
#if defined(__linux__) || defined(__APPLE__)
        rc = posix_spawn_file_actions_addchdir_np(&actions, cwd);
#else
        (void)cwd;
#endif
        if (!rc) rc = posix_spawnp(&pid, argv[0], &actions, NULL, (char *const *)argv, merged);
        posix_spawn_file_actions_destroy(&actions);
    }
    free(merged);
    if (rc) { snprintf(error, size, "CLI: could not start child process: %s", strerror(rc)); return 0; }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        snprintf(error, size, "CLI: could not collect child exit status: %s", strerror(errno));
        return 0;
    }
    if (!WIFEXITED(status)) {
        snprintf(error, size, "CLI: child terminated by signal %d", WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        return 0;
    }
    *code = (unsigned long)WEXITSTATUS(status);
    return 1;
}
#endif

int zsharp_cli_process(const char *cwd, const char *tool, char *const *args, size_t count,
                       char *const *overrides, size_t n, unsigned long *code,
                       char *error, size_t size) {
    if (!tool || !*tool || strchr(tool, '"') || !zsharp_cli_valid_text(tool, strlen(tool)) ||
        count > 65535 || n > 4096) {
        snprintf(error, size, "CLI: invalid executable or too many arguments");
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        const char *item = overrides[i];
        size_t len = item ? strcspn(item, "=") : 0;
        if (!len || !item[len] || !zsharp_cli_valid_text(item, strlen(item))) {
            snprintf(error, size, "CLI.runEnv expects NAME=value entries");
            return 0;
        }
        for (size_t j = 0; j < i; ++j) {
#ifdef _WIN32
            int same = !_strnicmp(overrides[j], item, len + 1);
#else
            int same = !strncmp(overrides[j], item, len + 1);
#endif
            if (same) { snprintf(error, size, "CLI.runEnv: duplicate environment variable"); return 0; }
        }
    }
    const char **argv = calloc(count + 2, sizeof(*argv));
    if (!argv) { snprintf(error, size, "CLI: out of memory preparing child arguments"); return 0; }
    argv[0] = tool;
    for (size_t i = 0; i < count; ++i) {
        if (!args[i] || !zsharp_cli_valid_text(args[i], strlen(args[i]))) {
            free(argv);
            snprintf(error, size, "CLI: invalid argument text");
            return 0;
        }
        argv[i + 1] = args[i];
    }
    int ok = run_child(cwd, argv, overrides, n, code, error, size);
    free(argv);
    return ok;
}
