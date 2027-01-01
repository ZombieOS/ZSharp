#define _CRT_SECURE_NO_WARNINGS

#include "runtime_report.h"

#include "projects/registry.h"
#include "zsharp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

typedef struct RuntimeReport {
    char *directory;
    char entry[256];
    char project[256];
#ifdef _WIN32
    LPTOP_LEVEL_EXCEPTION_FILTER previous_filter;
    volatile LONG handling_fault;
#endif
} RuntimeReport;

static RuntimeReport active;

static const char *entry_name(const char *entry) {
    const char *name = entry;
    if (!entry) return "unknown";
    for (; *entry; ++entry)
        if (*entry == '/' || *entry == '\\') name = entry + 1;
    return name;
}

/* Keep control characters out of labels rendered by terminals and file viewers. */
static void report_label(char *output, size_t capacity, const char *value) {
    size_t i = 0;
    while (i + 1 < capacity && value[i]) {
        unsigned char ch = (unsigned char)value[i];
        output[i++] = ch >= 32 && ch != 127 ? (char)ch : '?';
    }
    output[i] = '\0';
}

static int write_report(const RuntimeReport *report, const char *kind, const char *detail,
                        char *path, size_t path_size) {
    char contents[5120], version[64];
    int written;
    int year, month, day, hour, minute, second;
    const char *platform;
#ifdef _WIN32
    SYSTEMTIME stamp;
    DWORD bytes;
    platform = "Windows";
    GetLocalTime(&stamp);
    year = stamp.wYear; month = stamp.wMonth; day = stamp.wDay;
    hour = stamp.wHour; minute = stamp.wMinute; second = stamp.wSecond;
#else
    struct tm stamp;
    time_t now = time(NULL);
#ifdef __APPLE__
    platform = "macOS";
#else
    platform = "Linux";
#endif
    if (!localtime_r(&now, &stamp)) return 0;
    year = stamp.tm_year + 1900; month = stamp.tm_mon + 1; day = stamp.tm_mday;
    hour = stamp.tm_hour; minute = stamp.tm_min; second = stamp.tm_sec;
#endif
    written = snprintf(path, path_size, "%s/%02d%02d%02d-%04d-%02d-%02d.log",
                       report->directory, hour, minute, second, year, month, day);
    if (written < 0 || (size_t)written >= path_size) return 0;
#ifdef ZSHARP_BETA_RELEASE_VERSION
    snprintf(version, sizeof(version), "%s", ZSHARP_BETA_RELEASE_VERSION);
#else
    snprintf(version, sizeof(version), "%d.%d.%d.%d",
             ZSHARP_VERSION_MAJOR, ZSHARP_VERSION_MINOR,
             ZSHARP_VERSION_PATCH, ZSHARP_VERSION_REVISION);
#endif
    written = snprintf(contents, sizeof(contents),
        "Z# %s | %s | %04d-%02d-%02d %02d:%02d:%02d local\n"
        "Project: %s\nEntry: %s\n\n%s: %.4095s\n\n",
        version, platform, year, month, day, hour, minute, second,
        report->project, report->entry, kind, detail && *detail ? detail : "Unknown error");
    if (written < 0 || (size_t)written >= sizeof(contents)) return 0;
#ifdef _WIN32
    HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    int ok = WriteFile(file, contents, (DWORD)written, &bytes, NULL) && bytes == (DWORD)written;
    CloseHandle(file);
#else
    int file = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file < 0) return 0;
    int ok = write(file, contents, (size_t)written) == written;
    close(file);
#endif
    return ok;
}

static void report_failure(const RuntimeReport *report, const char *error) {
    char path[4096];
    if (report->directory && write_report(report, "Runtime error", error, path, sizeof(path)))
        fprintf(stderr, "Crash log: %s\n", path);
}

#ifdef _WIN32
static LONG WINAPI report_exception(EXCEPTION_POINTERS *exception) {
    if (InterlockedExchange(&active.handling_fault, 1) == 0 && active.directory) {
        char detail[144], path[4096];
        const EXCEPTION_RECORD *record = exception->ExceptionRecord;
        snprintf(detail, sizeof(detail), "Windows exception 0x%08lX at %p",
                 (unsigned long)record->ExceptionCode, record->ExceptionAddress);
        write_report(&active, "Native crash", detail, path, sizeof(path));
    }
    return active.previous_filter && active.previous_filter != report_exception
        ? active.previous_filter(exception) : EXCEPTION_CONTINUE_SEARCH;
}
#endif

static void prepare_report(RuntimeReport *report, const char *project_id, const char *entry) {
    report_label(report->project, sizeof(report->project), project_id ? project_id : "zsharp");
    report_label(report->entry, sizeof(report->entry), entry_name(entry));
}

void zsharp_runtime_report_begin(const char *project_id, const char *entry) {
    prepare_report(&active, project_id, entry);
#ifdef _WIN32
    active.directory = zsharp_registry_log_directory(project_id);
    if (active.directory) {
        ULONG stack_space = 32 * 1024;
        (void)SetThreadStackGuarantee(&stack_space);
        active.previous_filter = SetUnhandledExceptionFilter(report_exception);
    }
#endif
}

void zsharp_runtime_report_end(const char *error) {
#ifdef _WIN32
    if (active.directory) SetUnhandledExceptionFilter(active.previous_filter);
#endif
    if (error) {
        if (!active.directory) active.directory = zsharp_registry_log_directory(active.project);
        report_failure(&active, error);
    }
    free(active.directory);
    active = (RuntimeReport){0};
}

void zsharp_runtime_report_write(const char *project_id, const char *entry, const char *error) {
    RuntimeReport report = {0};
    prepare_report(&report, project_id, entry);
    report.directory = zsharp_registry_log_directory(project_id);
    report_failure(&report, error);
    free(report.directory);
}
