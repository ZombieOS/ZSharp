#define _CRT_SECURE_NO_WARNINGS

#include "zsharp.h"

#include "language/bytecode.h"
#include "cli/cli_fs.h"
#include "cli/cli_launcher.h"
#include "interop/compileccpp.h"
#include "desktop/app_icon.h"
#include "media/audio_api.h"
#include "media/speech_input.h"
#include "desktop/desktop.h"
#include "desktop/desktop_api.h"
#include "game/game_runtime.h"
#include "game/game_addons.h"
#include "desktop/hub.h"
#include "kernel/kernel_package.h"
#include "projects/package.h"
#include "projects/project.h"
#include "interop/provider_loader.h"
#include "projects/publisher.h"
#include "projects/registry.h"
#include "vm/runtime_report.h"
#include "cli/terminal.h"
#include "desktop/updater.h"
#ifdef ZSHARP_RYPE_BETA
#include "../rype/bridge.h"
#endif
#include "vm/vm.h"
#include "window/window.h"
#include "projects/zattributes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef _MSC_VER
/* SDL's modern TaskDialog path needs Common Controls v6. The legacy fallback
 * uses fixed-width buttons and clips "Play in Desktop Mode". */
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static char command_failure[4096];
static unsigned package_launch_depth;

static void prepare_audio_for_run(void) {
#if !defined(__ANDROID__)
    char ignored[512] = {0};
    /* Preparation only initializes/enumerates audio. A machine without an
     * audio host must still be able to run a non-audio Z# program. */
    (void)zsharp_audio_prepare(ignored, sizeof(ignored));
#endif
}

static void prepare_audio_for_program(const ZSharpProgram *program) {
#ifdef _WIN32
    /* Windows window programs initialize audio on their UI thread on demand. */
    if (program->script_type == ZSCRIPT_WINDOW) return;
#else
    (void)program;
#endif
    prepare_audio_for_run();
}

static void finish_audio_for_run(void) {
#if !defined(__ANDROID__)
    if (package_launch_depth == 0) {
        zsharp_speech_input_shutdown();
        zsharp_audio_shutdown();
    }
#endif
}

static void remember_failure(const char *message) {
    snprintf(command_failure, sizeof(command_failure), "%s",
             message == NULL || message[0] == '\0'
                 ? "The Z# runtime did not provide a reason."
                 : message);
}

static void print_help(void) {
    puts("Z# toolchain");
    puts("");
    puts("Usage:");
    puts("  zsharp --version");
    puts("  zsharp runtime-info");
    puts("  zsharp game-info");
    puts("  zsharp check <file.zsharp|file.zsmod|project.zsettings>");
    puts("  zsharp check-bytecode <file.zbc>");
    puts("  zsharp compile <file.zsharp|file.zsmod> -o <output.zbc>");
    puts("  zsharp compileccpp <project> \"<source.c>,<source.cpp>,<source.kt>\" [--target SXR]");
    puts("  zsharp pip <install|list|show|freeze|uninstall> [arguments]  (project Python packages)");
    puts("  zsharp package <app|game> <project> <filename> [--target SXR|Android|universal] [--unbytecode]");
    puts("  zsharp package pack <project> <filename> [--kernel] (source-only dependency)");
    puts("  zsharp package iso <project> <filename> [--link-object file.o|lib.a]... [--cc compiler] [--host-cc compiler] [--xorriso path] [--wsl]");
    puts("  zsharp package efi <project> <filename> [--zig path]");
    puts("  zsharp package <mod|dlc> <project> <filename>");
    puts("  zsharp addon <install|inspect> <file.zmod|file.zdlc>");
    puts("  zsharp addon list <game-pid>");
    puts("  zsharp addon remove <game-pid> <mod|dlc> <addon-pid>");
    puts("  zsharp open <file.zapp|file.zgame>");
    puts("  zsharp uninstall <file.zapp|file.zgame>");
    puts("  zsharp associate");
    puts("  zsharp hub [list|add <file.zapp|file.zgame>|remove <PID>|shortcut]");
    puts("  zsharp terminal <file.zapp|file.zgame>");
    puts("  zsharp update");
    puts("  zsharp publish [repository]");
    puts("  zsharp project <project-directory|project.zsettings>");
    puts("  zsharp run <file.zsharp|file.zapp|file.zgame> [options]...");
    puts("  zsharp run <file.zsharp> [--provider Project=library]... -- [script arguments]...");
    puts("  zsharp cli install <file.zapp>     register its console command");
    puts("  zsharp cli uninstall <file.zapp>   remove its registered command");
    puts("  zsharp run <file.zsharp> --headless [--provider Project=library]...");
    puts("  zsharp run-bytecode <file.zbc> [--provider Project=library]...");
    puts("  zsharp call <file.zsharp|file.zbc> Room:Function --result-file <json>");
    puts("              [--args-file <json>] [--provider Project=library]...");
}

static int has_source_extension(const char *path) {
    const char *extension = strrchr(path, '.');
    return extension != NULL && strcmp(extension, ZSHARP_SOURCE_EXTENSION) == 0;
}

static int is_package_file(const char *path) {
    const char *extension = strrchr(path, '.');
    return extension != NULL &&
           (strcmp(extension, ".zapp") == 0 ||
            strcmp(extension, ".zgame") == 0 || strcmp(extension, ".zpackage") == 0);
}

static int is_game_addon_file(const char *path) {
    const char *extension = strrchr(path, '.');
    char suffix[6];
    if (!extension || strlen(extension) != sizeof(suffix) - 1) return 0;
    for (size_t i = 0; i < sizeof(suffix); ++i) {
        char c = extension[i];
        suffix[i] = c >= 'A' && c <= 'Z' ? (char)(c + 'a' - 'A') : c;
    }
    return !strcmp(suffix, ".zmod") || !strcmp(suffix, ".zdlc");
}

static int report_game_addon_launch(void) {
    fputs("package error: install game add-ons with 'zsharp addon install <file.zmod|file.zdlc>'\n",
          stderr);
    return 2;
}

static int is_settings_file(const char *path) {
    const char *name = path;
    const char *cursor;
    for (cursor = path; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\') name = cursor + 1;
    }
    return strcmp(name, ZSHARP_SETTINGS_FILE) == 0;
}

static int file_exists(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    fclose(file);
    return 1;
}

static int parse_file(const char *path, ZSharpProgram *program) {
    ZSharpDiagnostic diagnostic;
    char error[256] = {0};
    const char *extension = strrchr(path, '.');
    int definition = extension && !strcmp(extension, ZSHARP_MOD_DEFINITION_EXTENSION);
    int ok;
    if (!has_source_extension(path) && !definition) {
        snprintf(command_failure, sizeof(command_failure),
                 "Z# source files must use %s or %s",
                 ZSHARP_SOURCE_EXTENSION, ZSHARP_MOD_DEFINITION_EXTENSION);
        fprintf(stderr, "error: %s\n", command_failure);
        return 0;
    }
    ok = zsharp_project_parse_file(path, program, &diagnostic, error,
                                   sizeof(error));
    if (ok && (definition != (program->script_type == ZSCRIPT_MOD_DEFINITION) ||
        (definition && !zsharp_mod_definition_valid(program, error, sizeof(error))))) {
        if (!*error) snprintf(error, sizeof(error), "use type.script:mod with a .zsmod file");
        memset(&diagnostic, 0, sizeof(diagnostic));
        zsharp_program_free(program);
        ok = 0;
    }
    if (!ok) {
        if (diagnostic.message[0] != '\0') {
            snprintf(command_failure, sizeof(command_failure),
                     "%s:%u:%u: %s", path, diagnostic.line,
                     diagnostic.column, diagnostic.message);
            fprintf(stderr, "%s:%u:%u: error: %s\n", path, diagnostic.line,
                    diagnostic.column, diagnostic.message);
        } else {
            remember_failure(error);
            fprintf(stderr, "error: %s\n", error);
        }
    }
    return ok;
}

static int load_project_settings(const char *project_root,
                                 ZSharpSettings *settings,
                                 int validate_application_assets) {
    ZSharpDiagnostic diagnostic;
    char error[4096] = {0};
    if (zsharp_settings_load(project_root, settings, &diagnostic, error,
                             sizeof(error))) {
        if (!validate_application_assets ||
            zsharp_project_validate_settings(settings, project_root, error,
                                             sizeof(error))) {
            return 1;
        }
        zsharp_settings_free(settings);
        remember_failure(error);
        fprintf(stderr, "compile error: %s\n", error);
        return 0;
    }
    if (diagnostic.message[0] != '\0') {
        snprintf(command_failure, sizeof(command_failure),
                 "%s:%u:%u: %s", ZSHARP_SETTINGS_FILE,
                 diagnostic.line, diagnostic.column, diagnostic.message);
        fprintf(stderr, "%s:%u:%u: compile error: %s\n",
                ZSHARP_SETTINGS_FILE, diagnostic.line, diagnostic.column,
                diagnostic.message);
    } else {
        remember_failure(error);
        fprintf(stderr, "compile error: %s\n", error);
    }
    return 0;
}

static int load_settings_or_report(const char *project_root,
                                   ZSharpSettings *settings) {
    return load_project_settings(project_root, settings, 1);
}

static char *settings_parent_directory(const char *path) {
    const char *last_separator = NULL;
    const char *cursor;
    for (cursor = path; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\') last_separator = cursor;
    }
    if (last_separator == NULL) return zsharp_copy_text(".", 1);
    if (last_separator == path) return zsharp_copy_text(path, 1);
    return zsharp_copy_text(path, (size_t)(last_separator - path));
}

static char *join_project_path(const char *root, const char *relative) {
    size_t root_length = strlen(root);
    size_t relative_length = strlen(relative);
    int separator = root_length > 0 && root[root_length - 1] != '/' &&
                    root[root_length - 1] != '\\';
    char *result = (char *)malloc(root_length + (size_t)separator +
                                  relative_length + 1);
    if (result == NULL) return NULL;
    memcpy(result, root, root_length);
    if (separator) {
#ifdef _WIN32
        result[root_length++] = '\\';
#else
        result[root_length++] = '/';
#endif
    }
    memcpy(result + root_length, relative, relative_length + 1);
    return result;
}

static const char *runtime_platform_id(void) {
#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
    return "windows-aarch64";
#elif defined(_WIN32)
    return "windows-x86_64";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "macos-aarch64";
#elif defined(__APPLE__)
    return "macos-x86_64";
#elif defined(__linux__) && defined(__aarch64__)
    return "linux-aarch64";
#else
    return "linux-x86_64";
#endif
}

static int run_native_startup(const char *path, int argc, char **argv,
                              int first_option) {
    char *directory = settings_parent_directory(path);
    int result = 1;
    if (directory == NULL) {
        remember_failure("out of memory");
        return 1;
    }
#ifdef _WIN32
    STARTUPINFOA startup_info;
    PROCESS_INFORMATION process_info;
    size_t length = strlen(path) + 3;
    int index;
    char *command;
    for (index = first_option; index < argc; index++)
        length += strlen(argv[index]) + 4;
    command = (char *)malloc(length + 1);
    if (command == NULL) {
        free(directory);
        remember_failure("out of memory");
        return 1;
    }
    sprintf(command, "\"%s\"", path);
    for (index = first_option; index < argc; index++) {
        strcat(command, " \"");
        strcat(command, argv[index]);
        strcat(command, "\"");
    }
    memset(&startup_info, 0, sizeof(startup_info));
    memset(&process_info, 0, sizeof(process_info));
    startup_info.cb = sizeof(startup_info);
    if (!CreateProcessA(path, command, NULL, NULL, FALSE, 0, NULL, directory,
                        &startup_info, &process_info)) {
        snprintf(command_failure, sizeof(command_failure),
                 "Could not start native application (Windows error %lu).",
                 (unsigned long)GetLastError());
    } else {
        DWORD exit_code = 1;
        WaitForSingleObject(process_info.hProcess, INFINITE);
        GetExitCodeProcess(process_info.hProcess, &exit_code);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        result = (int)exit_code;
        if (exit_code != 0) snprintf(command_failure, sizeof(command_failure),
            "Native application exited with code %lu (0x%08lX).",
            (unsigned long)exit_code, (unsigned long)exit_code);
    }
    free(command);
#else
    pid_t child;
    char **child_argv;
    int option_count = argc - first_option;
    int index;
    chmod(path, 0700);
    child_argv = (char **)calloc((size_t)option_count + 2, sizeof(char *));
    if (child_argv == NULL) {
        free(directory);
        remember_failure("out of memory");
        return 1;
    }
    child_argv[0] = (char *)path;
    for (index = 0; index < option_count; index++)
        child_argv[index + 1] = argv[first_option + index];
    child = fork();
    if (child == 0) {
        if (chdir(directory) != 0) _exit(126);
        execv(path, child_argv);
        _exit(127);
    } else if (child < 0) {
        snprintf(command_failure, sizeof(command_failure),
                 "Could not start native application: %s.", strerror(errno));
    } else {
        int status;
        if (waitpid(child, &status, 0) >= 0) {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
            if (WIFSIGNALED(status)) snprintf(command_failure, sizeof(command_failure),
                "Native application terminated by signal %d.", WTERMSIG(status));
            else if (result != 0) snprintf(command_failure, sizeof(command_failure),
                "Native application exited with code %d.", result);
        }
    }
    free(child_argv);
#endif
    free(directory);
    return result;
}

static int check_command(const char *source_path) {
    ZSharpProgram program;
    char error[4096] = {0};
    char *project_root;
    ZSharpSettings settings;
    if (!parse_file(source_path, &program)) {
        return 1;
    }
    project_root = zsharp_project_find_root(source_path, error, sizeof(error));
    if (project_root == NULL ||
        !load_settings_or_report(project_root, &settings)) {
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (!zsharp_project_validate(&program, &settings, project_root, error,
                                 sizeof(error))) {
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        fprintf(stderr, "compile error: %s\n", error);
        return 1;
    }
    zsharp_settings_free(&settings);
    free(project_root);
    zsharp_program_free(&program);
    printf("%s: syntax accepted\n", source_path);
    return 0;
}

static int check_settings_command(const char *settings_path) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    char error[512] = {0};
    char *project_root;
    if (!zsharp_settings_parse_file(settings_path, &settings, &diagnostic,
                                    error, sizeof(error))) {
        if (diagnostic.message[0] != '\0') {
            fprintf(stderr, "%s:%u:%u: compile error: %s\n", settings_path,
                    diagnostic.line, diagnostic.column, diagnostic.message);
        } else {
            fprintf(stderr, "compile error: %s\n", error);
        }
        return 1;
    }
    project_root = settings_parent_directory(settings_path);
    if (project_root == NULL ||
        !zsharp_project_validate_settings(&settings, project_root, error,
                                          sizeof(error))) {
        fprintf(stderr, "compile error: %s\n",
                project_root == NULL ? "out of memory" : error);
        free(project_root);
        zsharp_settings_free(&settings);
        return 1;
    }
    free(project_root);
    printf("%s: settings accepted (PID %s, Z%u)\n", settings_path,
           settings.project_id, settings.zsharp_version[0]);
    zsharp_settings_free(&settings);
    return 0;
}

static int compile_command(const char *source_path, const char *output_path) {
    ZSharpProgram program;
    char error[256];
    int ok;
    char *project_root;
    ZSharpSettings settings;
    unsigned char project_identity[ZSHARP_SHA256_SIZE];
    unsigned char build_hash[ZSHARP_SHA256_SIZE];
    char project_identity_hex[ZSHARP_SHA256_SIZE * 2 + 1];
    char build_hash_hex[ZSHARP_SHA256_SIZE * 2 + 1];
    if (!parse_file(source_path, &program)) {
        return 1;
    }
    project_root = zsharp_project_find_root(source_path, error, sizeof(error));
    if (project_root == NULL ||
        !load_settings_or_report(project_root, &settings)) {
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (!zsharp_project_validate(&program, &settings, project_root, error,
                                 sizeof(error))) {
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        fprintf(stderr, "compile error: %s\n", error);
        return 1;
    }
    free(project_root);
    ok = zsharp_bytecode_write(output_path, &program, settings.project_id,
                               project_identity, build_hash, error,
                               sizeof(error));
    zsharp_settings_free(&settings);
    zsharp_program_free(&program);
    if (!ok) {
        fprintf(stderr, "error: %s\n", error);
        return 1;
    }
    zsharp_hash_hex(project_identity, project_identity_hex);
    zsharp_hash_hex(build_hash, build_hash_hex);
    printf("project identity: %s\n", project_identity_hex);
    printf("build SHA-256: %s\n", build_hash_hex);
    return 0;
}

static int check_bytecode_command(const char *bytecode_path) {
    ZSharpProgram program;
    ZSharpSettings settings;
    char error[512] = {0};
    char *project_root;
    if (!zsharp_bytecode_read(bytecode_path, &program, error,
                              sizeof(error))) {
        fprintf(stderr, "error: %s\n", error);
        return 1;
    }
    project_root = zsharp_project_find_root(bytecode_path, error, sizeof(error));
    if (project_root == NULL ||
        !load_settings_or_report(project_root, &settings)) {
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (strcmp(program.project_id, settings.project_id) != 0) {
        snprintf(error, sizeof(error),
                 "bytecode belongs to PID '%s', but this project is '%s'",
                 program.project_id, settings.project_id);
    } else if (zsharp_project_validate(&program, &settings, project_root,
                                       error, sizeof(error))) {
        printf("%s: bytecode accepted\n", bytecode_path);
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        return 0;
    }
    fprintf(stderr, "compile error: %s\n", error);
    zsharp_settings_free(&settings);
    free(project_root);
    zsharp_program_free(&program);
    return 1;
}

static void unload_providers(ZSharpLoadedProvider *loaded, size_t count) {
    while (count > 0) zsharp_provider_unload(&loaded[--count]);
    free(loaded);
}

static int load_providers(int argc, char **argv, int first,
                          ZSharpLoadedProvider **loaded_output,
                          ZSharpProviderBinding **bindings_output,
                          size_t *count_output, char *error,
                          size_t error_size) {
    size_t capacity = (size_t)(argc - first) / 2;
    ZSharpLoadedProvider *loaded = NULL;
    ZSharpProviderBinding *bindings = NULL;
    size_t count = 0;
    int index;
    if (capacity > 0) {
        loaded = (ZSharpLoadedProvider *)calloc(capacity, sizeof(*loaded));
        bindings = (ZSharpProviderBinding *)calloc(capacity,
                                                    sizeof(*bindings));
        if (loaded == NULL || bindings == NULL) {
            free(loaded);
            free(bindings);
            snprintf(error, error_size, "out of memory");
            return 0;
        }
    }
    for (index = first; index < argc;) {
        size_t previous;
        if (strcmp(argv[index], "--") == 0) break;
        if (strcmp(argv[index], "--provider") != 0) {
            snprintf(error, error_size, "unknown run option '%s'", argv[index]);
            unload_providers(loaded, count);
            free(bindings);
            return 0;
        }
        if (index + 1 >= argc) {
            snprintf(error, error_size,
                     "--provider requires Project=path-to-library");
            unload_providers(loaded, count);
            free(bindings);
            return 0;
        }
        if (!zsharp_provider_load(argv[index + 1], &loaded[count], error,
                                  error_size)) {
            unload_providers(loaded, count);
            free(bindings);
            return 0;
        }
        for (previous = 0; previous < count; previous++) {
            if (strcmp(loaded[previous].binding.project_name,
                       loaded[count].binding.project_name) == 0) {
                snprintf(error, error_size,
                         "provider project '%s' was registered more than once",
                         loaded[count].binding.project_name);
                zsharp_provider_unload(&loaded[count]);
                unload_providers(loaded, count);
                free(bindings);
                return 0;
            }
        }
        bindings[count] = loaded[count].binding;
        count++;
        index += 2;
    }
    *loaded_output = loaded;
    *bindings_output = bindings;
    *count_output = count;
    return 1;
}

static int prepare_run_dependencies(const char *root, int argc, char **argv,
                                    int first_option, char *error, size_t error_size) {
    char **ids = (char **)calloc((size_t)argc + 1, sizeof(*ids));
    size_t count = 0, index;
    int option, ok;
    if (!ids) { snprintf(error, error_size, "out of memory"); return 0; }
    for (option = first_option; option + 1 < argc; option++) {
        if (strcmp(argv[option], "--") == 0) break;
        if (strcmp(argv[option], "--provider") == 0) {
            const char *equal = strchr(argv[++option], '=');
            if (equal) {
                ids[count] = zsharp_copy_text(argv[option], (size_t)(equal - argv[option]));
                if (!ids[count]) { for (index = 0; index < count; index++) free(ids[index]); free(ids); return 0; }
                count++;
            }
        }
    }
    ok = zsharp_package_prepare_dependencies(root, (const char *const *)ids, count, error, error_size);
    for (index = 0; index < count; index++) free(ids[index]);
    free(ids);
    return ok;
}

/* A separate response file keeps application Print output out of the Python
 * protocol. The caller supplies a private filename; replace it atomically. */
static int write_call_response(const char *path, const char *value,
                                const char *error) {
    char *temporary = (char *)malloc(strlen(path) + 80);
    FILE *file = NULL;
    unsigned attempt;
    int ok;
    if (temporary == NULL) return 0;
    for (attempt = 0; attempt < 16; attempt++) {
#ifdef _WIN32
        unsigned long process = (unsigned long)GetCurrentProcessId();
#else
        unsigned long process = (unsigned long)getpid();
#endif
        snprintf(temporary, strlen(path) + 80, "%s.tmp-%lu-%u",
                 path, process, attempt);
        file = fopen(temporary, "wbx");
        if (file != NULL || errno != EEXIST) break;
    }
    if (file == NULL) { free(temporary); return 0; }
    if (value != NULL) {
        fprintf(file, "{\"ok\":true,\"value\":%s}\n", value);
    } else {
        const unsigned char *cursor = (const unsigned char *)error;
        fputs("{\"ok\":false,\"error\":\"", file);
        for (; *cursor != '\0'; cursor++) {
            if (*cursor == '"' || *cursor == '\\') {
                fputc('\\', file);
                fputc(*cursor, file);
            } else if (*cursor < 32) {
                fprintf(file, "\\u%04x", (unsigned)*cursor);
            } else {
                fputc(*cursor, file);
            }
        }
        fputs("\"}\n", file);
    }
    ok = !ferror(file);
    if (fclose(file) != 0) ok = 0;
    if (ok) {
#ifdef _WIN32
        ok = MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        ok = rename(temporary, path) == 0;
#endif
    }
    if (!ok) remove(temporary);
    free(temporary);
    return ok;
}

static int call_same_file(const char *left, const char *right) {
    if (left == NULL || right == NULL) return 0;
    if (strcmp(left, right) == 0) return 1;
#ifdef _WIN32
    {
        BY_HANDLE_FILE_INFORMATION a, b;
        HANDLE first = CreateFileA(left, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        HANDLE second = CreateFileA(right, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        int same = first != INVALID_HANDLE_VALUE && second != INVALID_HANDLE_VALUE &&
            GetFileInformationByHandle(first, &a) &&
            GetFileInformationByHandle(second, &b) &&
            a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
            a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
        if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
        if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
        return same;
    }
#else
    {
        struct stat a, b;
        return stat(left, &a) == 0 && stat(right, &b) == 0 &&
               a.st_dev == b.st_dev && a.st_ino == b.st_ino;
    }
#endif
}

static int call_identifier(const char *name) {
    const unsigned char *cursor = (const unsigned char *)name;
    if (!( (*cursor >= 'A' && *cursor <= 'Z') ||
           (*cursor >= 'a' && *cursor <= 'z') || *cursor == '_')) return 0;
    for (cursor++; *cursor; cursor++)
        if (!( (*cursor >= 'A' && *cursor <= 'Z') ||
               (*cursor >= 'a' && *cursor <= 'z') ||
               (*cursor >= '0' && *cursor <= '9') || *cursor == '_')) return 0;
    return 1;
}

static int call_command(int argc, char **argv) {
    ZSharpProgram program = {0};
    ZSharpSettings settings = {0};
    ZSharpDiagnostic diagnostic = {0};
    ZSharpLoadedProvider *loaded = NULL;
    ZSharpProviderBinding *bindings = NULL;
    size_t provider_count = 0;
    char error[4096] = {0};
    const char *args_path = NULL, *result_path = NULL;
    char *project_root = NULL, *arguments = NULL, *result = NULL, *room = NULL;
    char **provider_argv = NULL;
    int provider_argc = 0, index, ok = 0, settings_loaded = 0;
    int response_safe = 1, exit_code = 1;
    const char *function_name, *separator, *extension;
    if (argc < 4) {
        fputs("error: use 'zsharp call <file.zsharp|file.zbc> Room:Function "
              "--result-file <json> [--args-file <json>]'\n", stderr);
        return 2;
    }
    provider_argv = (char **)calloc((size_t)argc, sizeof(*provider_argv));
    if (provider_argv == NULL) { snprintf(error, sizeof(error), "out of memory"); goto done; }
    for (index = 4; index < argc; index += 2) {
        if (index + 1 >= argc) {
            snprintf(error, sizeof(error), "call option '%s' needs a value", argv[index]);
            exit_code = 2; goto done;
        }
        if (strcmp(argv[index], "--args-file") == 0 && args_path == NULL)
            args_path = argv[index + 1];
        else if (strcmp(argv[index], "--result-file") == 0 && result_path == NULL)
            result_path = argv[index + 1];
        else if (strcmp(argv[index], "--provider") == 0) {
            provider_argv[provider_argc++] = argv[index];
            provider_argv[provider_argc++] = argv[index + 1];
        } else {
            snprintf(error, sizeof(error), "unknown or repeated call option '%s'", argv[index]);
            exit_code = 2; goto done;
        }
    }
    if (result_path == NULL || result_path[0] == '\0') {
        snprintf(error, sizeof(error), "call requires --result-file <json>");
        exit_code = 2; goto done;
    }
    if (call_same_file(result_path, argv[2]) || call_same_file(result_path, args_path)) {
        response_safe = 0;
        snprintf(error, sizeof(error), "result file must not overwrite source or argument files");
        goto done;
    }
    separator = strchr(argv[3], ':');
    if (separator == NULL || strchr(separator + 1, ':') != NULL) {
        snprintf(error, sizeof(error), "call target must be Room:Function");
        exit_code = 2; goto done;
    }
    room = zsharp_copy_text(argv[3], (size_t)(separator - argv[3]));
    function_name = separator + 1;
    if (room == NULL) { snprintf(error, sizeof(error), "out of memory"); goto done; }
    if (!call_identifier(room) || !call_identifier(function_name)) {
        snprintf(error, sizeof(error), "call target must contain valid room and function names");
        exit_code = 2; goto done;
    }
    extension = strrchr(argv[2], '.');
    if (!has_source_extension(argv[2]) &&
        (extension == NULL || strcmp(extension, ".zbc") != 0)) {
        snprintf(error, sizeof(error), "call requires a .zsharp or .zbc file");
        exit_code = 2; goto done;
    }
    arguments = (char *)malloc(1024 * 1024 + 2);
    if (arguments == NULL) { snprintf(error, sizeof(error), "out of memory"); goto done; }
    if (args_path != NULL) {
        FILE *input = fopen(args_path, "rb");
        size_t length;
        int failed;
        if (input == NULL) { snprintf(error, sizeof(error), "could not read call arguments '%s'", args_path); goto done; }
        length = fread(arguments, 1, 1024 * 1024 + 1, input);
        failed = ferror(input);
        fclose(input);
        if (failed || length > 1024 * 1024 || memchr(arguments, '\0', length) != NULL) {
            snprintf(error, sizeof(error), "call arguments must be JSON text of at most 1 MiB without NUL bytes");
            goto done;
        }
        arguments[length] = '\0';
    } else strcpy(arguments, "[]");
    project_root = zsharp_project_find_root(argv[2], error, sizeof(error));
    if (project_root == NULL) goto done;
    {
        size_t length = strlen(project_root) + strlen(ZSHARP_SETTINGS_FILE) + 2;
        char *settings_path = (char *)malloc(length);
        if (settings_path == NULL) { snprintf(error, sizeof(error), "out of memory"); goto done; }
        snprintf(settings_path, length, "%s/%s", project_root, ZSHARP_SETTINGS_FILE);
        response_safe = !call_same_file(result_path, settings_path);
        free(settings_path);
        if (!response_safe) { snprintf(error, sizeof(error), "result file must not overwrite project.zsettings"); goto done; }
    }
    if (!prepare_run_dependencies(project_root, provider_argc, provider_argv, 0, error, sizeof(error))) goto done;
    if (has_source_extension(argv[2])) {
        if (!zsharp_project_parse_file(argv[2], &program, &diagnostic, error, sizeof(error))) {
            if (diagnostic.message[0]) snprintf(error, sizeof(error), "%s:%u:%u: %s",
                argv[2], diagnostic.line, diagnostic.column, diagnostic.message);
            goto done;
        }
    } else if (!zsharp_bytecode_read(argv[2], &program, error, sizeof(error))) goto done;
    if (!load_settings_or_report(project_root, &settings)) {
        snprintf(error, sizeof(error), "%s", command_failure); goto done;
    }
    settings_loaded = 1;
    if (has_source_extension(argv[2])) {
        program.project_id = zsharp_copy_text(settings.project_id, strlen(settings.project_id));
        if (program.project_id == NULL) { snprintf(error, sizeof(error), "out of memory"); goto done; }
    } else if (program.project_id == NULL || strcmp(program.project_id, settings.project_id) != 0) {
        snprintf(error, sizeof(error), "bytecode project PID does not match project.zsettings"); goto done;
    }
    if (!zsharp_project_validate(&program, &settings, project_root, error, sizeof(error))) goto done;
    if (!load_providers(provider_argc, provider_argv, 0, &loaded, &bindings,
                         &provider_count, error, sizeof(error))) goto done;
    zsharp_runtime_report_begin(program.project_id, argv[2]);
    ok = zsharp_vm_call_with_providers(&program, project_root, bindings,
        provider_count, room, function_name, arguments, &result, error, sizeof(error));
    zsharp_runtime_report_end(ok ? NULL : error);
    finish_audio_for_run();
done:
    if (result_path != NULL) {
        /* Also guard failed option/target parses, before project loading. */
        char ignored[256] = {0};
        char *root = zsharp_project_find_root(argv[2], ignored, sizeof(ignored));
        const char *basename = strrchr(result_path, '/');
        const char *backslash = strrchr(result_path, '\\');
        if (backslash != NULL && (basename == NULL || backslash > basename)) basename = backslash;
        basename = basename == NULL ? result_path : basename + 1;
        if (strcmp(basename, ZSHARP_SETTINGS_FILE) == 0) response_safe = 0;
        if (root != NULL) {
            size_t length = strlen(root) + strlen(ZSHARP_SETTINGS_FILE) + 2;
            char *path = (char *)malloc(length);
            if (path == NULL) response_safe = 0;
            else {
                snprintf(path, length, "%s/%s", root, ZSHARP_SETTINGS_FILE);
                if (call_same_file(result_path, path)) response_safe = 0;
                free(path);
            }
        }
        free(root);
        if (!response_safe) {
            ok = 0;
            snprintf(error, sizeof(error), "result file must not overwrite project source, settings or arguments");
        }
    }
    if (call_same_file(result_path, argv[2]) || call_same_file(result_path, args_path)) {
        response_safe = 0; ok = 0;
        snprintf(error, sizeof(error), "result file must not overwrite source or argument files");
    }
    if (!ok && error[0] == '\0') snprintf(error, sizeof(error), "Z# function call failed");
    if (result_path != NULL && response_safe &&
        !write_call_response(result_path, ok ? result : NULL, error)) {
        fprintf(stderr, "call error: could not write response '%s'\n", result_path);
        ok = 0;
    }
    if (!ok) fprintf(stderr, "call error: %s\n", error);
    unload_providers(loaded, provider_count);
    free(bindings);
    if (settings_loaded) zsharp_settings_free(&settings);
    zsharp_program_free(&program);
    free(provider_argv); free(project_root); free(arguments); free(result); free(room);
    return ok ? 0 : exit_code;
}

typedef struct PackageLaunch {
    const char *path;
    const char *name;
    int new_install;
    ZSharpConsole *console;
} PackageLaunch;

/* Options are already validated by load_providers. Keep the caller's argv
 * separate from runtime flags, even when a tool accepts the same flags. */
static int execute_entry(ZSharpProgram *program, const char *root,
                         const ZSharpProviderBinding *providers, size_t count,
                         int argc, char **argv, int first, const PackageLaunch *package,
                         int *exit_code, char *error, size_t error_size) {
    /* Console scripts run on the owner thread and can initialize audio at
     * first use. Avoid starting a hotplug worker for a non-audio command. */
    if (program->script_type != ZSCRIPT_NORMAL || (package && !package->console))
        prepare_audio_for_program(program);
    if (package && package->console) {
        int ok = zsharp_vm_run_console(program, root, providers, count, package->console,
                                       error, error_size);
        *exit_code = package->console->exit_code;
        return ok;
    }
    if (program->script_type != ZSCRIPT_NORMAL || package) {
        return zsharp_vm_run_with_providers(program, root, providers, count, error, error_size);
    }
    int start = first;
    while (start < argc && strcmp(argv[start], "--")) start += 2;
    if (start < argc) start++;
    ZSharpConsole console = {0};
    console.argc = argc - start;
    char *cwd = zsharp_cli_cwd(error, error_size);
    if (!cwd) return 0;
    console.cwd = cwd;
#ifdef _WIN32
    char **utf8 = NULL;
    if (console.argc && !zsharp_cli_windows_args(console.argc, &utf8, error, error_size)) {
        free(cwd);
        return 0;
    }
    console.argv = (const char *const *)utf8;
#else
    console.argv = (const char *const *)(argv + start);
#endif
    int ok = zsharp_vm_run_console(program, root, providers, count, &console, error, error_size);
    *exit_code = console.exit_code;
#ifdef _WIN32
    for (int i = 0; i < console.argc; i++) free(utf8[i]);
    free(utf8);
#endif
    free(cwd);
    return ok;
}

static void register_package_desktop(const PackageLaunch *package,
                                     const ZSharpSettings *settings,
                                     const char *root,
                                     const ZSharpProgram *program);

static const char *window_design_icon(const ZSharpProgram *program) {
    if (program == NULL || !program->has_window) return NULL;
    for (size_t i = 0; i < program->window.element_count; i++) {
        const ZSharpUIElement *element = &program->window.elements[i];
        if (element->type != ZUI_DESIGN) continue;
        for (size_t j = 0; j < element->property_count; j++) {
            const ZSharpUIProperty *property = &element->properties[j];
            if (strcmp(property->name, "icon") == 0) return property->text_value;
        }
    }
    return NULL;
}

static void register_application_icon(const ZSharpSettings *settings,
                                      const char *project_root,
                                      const char *entry_path, int entry_kind,
                                      const char *legacy_icon) {
    char *icon;
    char icon_error[512] = {0};
    icon = zsharp_app_icon_for_window(project_root, settings->project_id,
                                      legacy_icon, icon_error,
                                      sizeof(icon_error));
    if (!zsharp_app_export_launch_metadata(settings->project_id,
            settings->project_name, icon, icon_error, sizeof(icon_error)))
        fprintf(stderr, "application identity warning: %s\n", icon_error);
    if (getenv("ZSHARP_SKIP_DESKTOP_INTEGRATION") == NULL &&
        (icon == NULL || !zsharp_desktop_register_application(
            settings->project_name, settings->project_id, entry_path,
            entry_kind, icon, icon_error, sizeof(icon_error))))
        fprintf(stderr, "launcher warning: %s\n",
                icon_error[0] ? icon_error : "could not prepare the application icon");
    free(icon);
}

static int run_source_command(const char *source_path, int argc, char **argv,
                              int first_option, int force_game, int headless,
                              const PackageLaunch *package) {
    ZSharpProgram program = {0};
    ZSharpLoadedProvider *loaded = NULL;
    ZSharpProviderBinding *bindings = NULL;
    size_t provider_count = 0;
    char error[4096] = {0};
    char *project_root;
    ZSharpSettings settings;
    int ok;
    command_failure[0] = '\0';
    project_root = zsharp_project_find_root(source_path, error, sizeof(error));
    if (project_root == NULL) {
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    if (headless) {
        const ZSharpDependency *dependency;
        /* The server entry is independent of the project's window, icon,
           scene, splash, or native startup files. */
        if (!load_project_settings(project_root, &settings, 0)) {
            free(project_root);
            return 1;
        }
        dependency = zsharp_settings_find_dependency(&settings, "zsharpheadless");
        if (dependency == NULL || dependency->version[0] < 1) {
            fputs("dependency error: --headless requires zsharpheadless:1.0.0.0 "
                  "or newer in project.zsettings Dependencies\n", stderr);
            zsharp_settings_free(&settings);
            free(project_root);
            return 1;
        }
    }
    if (!prepare_run_dependencies(project_root, argc, argv, first_option, error, sizeof(error))) {
        remember_failure(error);
        fprintf(stderr, "dependency error: %s\n", error);
        if (headless) zsharp_settings_free(&settings);
        free(project_root); return 1;
    }
    if (!parse_file(source_path, &program)) {
        if (headless) zsharp_settings_free(&settings);
        free(project_root);
        return 1;
    }
    if (force_game) program.script_type = ZSCRIPT_GAME;
    if (headless && program.script_type != ZSCRIPT_NORMAL) {
        fputs("runtime error: --headless requires a normal zsharp = type.script entry\n",
              stderr);
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (!headless && !load_settings_or_report(project_root, &settings)) {
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (!zsharp_project_validate(&program, &settings, project_root, error,
                                 sizeof(error))) {
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "compile error: %s\n", error);
        return 1;
    }
    program.project_id = zsharp_copy_text(settings.project_id,
                                          strlen(settings.project_id));
    if (program.project_id == NULL) {
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        remember_failure("out of memory");
        fprintf(stderr, "runtime error: out of memory\n");
        return 1;
    }
    if (package != NULL) {
        if (!package->console) register_package_desktop(package, &settings, project_root, &program);
    } else if (!headless) {
        char startup_error[512] = {0};
        if (program.script_type == ZSCRIPT_WINDOW ||
            program.script_type == ZSCRIPT_GAME ||
            program.script_type == ZSCRIPT_LEGACY_GAME)
            register_application_icon(&settings, project_root, source_path,
                                        ZDESKTOP_APP_SOURCE, window_design_icon(&program));
        if (!zsharp_desktop_apply_startup(&settings, source_path, 0,
                                           startup_error, sizeof(startup_error)))
            fprintf(stderr, "startup warning: %s\n", startup_error);
    }
    zsharp_settings_free(&settings);
    if (!load_providers(argc, argv, first_option, &loaded, &bindings,
                        &provider_count, error, sizeof(error))) {
        free(project_root);
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    int exit_code = 0;
    zsharp_runtime_report_begin(program.project_id, source_path);
    if (headless) {
        ok = zsharp_vm_run_headless_with_providers(&program, project_root,
            bindings, provider_count, error, sizeof(error));
    } else {
        ok = execute_entry(&program, project_root, bindings, provider_count, argc,
                           argv, first_option, package, &exit_code, error, sizeof(error));
    }
    zsharp_runtime_report_end(ok ? NULL : error);
    finish_audio_for_run();
    unload_providers(loaded, provider_count);
    free(bindings);
    free(project_root);
    zsharp_program_free(&program);
    if (!ok) {
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    return exit_code;
}

static int run_bytecode_command(const char *bytecode_path, int argc,
                                char **argv, int first_option,
                                int force_game, const PackageLaunch *package) {
    ZSharpProgram program;
    ZSharpLoadedProvider *loaded = NULL;
    ZSharpProviderBinding *bindings = NULL;
    size_t provider_count = 0;
    char error[4096] = {0};
    char *project_root;
    ZSharpSettings settings;
    int ok = zsharp_bytecode_read(bytecode_path, &program, error, sizeof(error));
    if (!ok) {
        remember_failure(error);
        fprintf(stderr, "error: %s\n", error);
        return 1;
    }
    if (force_game) program.script_type = ZSCRIPT_GAME;
    project_root = zsharp_project_find_root(bytecode_path, error, sizeof(error));
    if (project_root == NULL) {
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    if (!prepare_run_dependencies(project_root, argc, argv, first_option, error, sizeof(error))) {
        remember_failure(error);
        fprintf(stderr, "dependency error: %s\n", error);
        free(project_root); zsharp_program_free(&program); return 1;
    }
    if (!load_settings_or_report(project_root, &settings)) {
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (strcmp(program.project_id, settings.project_id) != 0) {
        snprintf(error, sizeof(error),
                 "bytecode belongs to project PID '%s', but the current "
                 "project PID is '%s'",
                 program.project_id, settings.project_id);
        remember_failure(error);
        fprintf(stderr,
                "runtime error: %s\n", error);
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        return 1;
    }
    if (!zsharp_project_validate(&program, &settings, project_root, error,
                                 sizeof(error))) {
        zsharp_settings_free(&settings);
        free(project_root);
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "compile error: %s\n", error);
        return 1;
    }
    if (package != NULL) {
        if (!package->console) register_package_desktop(package, &settings, project_root, &program);
    } else {
        char startup_error[512] = {0};
        if (program.script_type == ZSCRIPT_WINDOW ||
            program.script_type == ZSCRIPT_GAME ||
            program.script_type == ZSCRIPT_LEGACY_GAME)
            register_application_icon(&settings, project_root, bytecode_path,
                                        ZDESKTOP_APP_BYTECODE, window_design_icon(&program));
        if (!zsharp_desktop_apply_startup(&settings, bytecode_path,
                                          ZDESKTOP_ENTRY_BYTECODE,
                                          startup_error, sizeof(startup_error)))
            fprintf(stderr, "startup warning: %s\n", startup_error);
    }
    zsharp_settings_free(&settings);
    if (!load_providers(argc, argv, first_option, &loaded, &bindings,
                        &provider_count, error, sizeof(error))) {
        free(project_root);
        zsharp_program_free(&program);
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    int exit_code = 0;
    zsharp_runtime_report_begin(program.project_id, bytecode_path);
    ok = execute_entry(&program, project_root, bindings, provider_count, argc,
                       argv, first_option, package, &exit_code, error, sizeof(error));
    zsharp_runtime_report_end(ok ? NULL : error);
    finish_audio_for_run();
    unload_providers(loaded, provider_count);
    free(bindings);
    free(project_root);
    zsharp_program_free(&program);
    if (!ok) {
        remember_failure(error);
        fprintf(stderr, "runtime error: %s\n", error);
        return 1;
    }
    return exit_code;
}

static int project_command(const char *project_path) {
    char error[512] = {0};
    char *project_root = zsharp_project_find_root(project_path, error,
                                                  sizeof(error));
    ZSharpSettings settings;
    if (project_root == NULL) {
        fprintf(stderr, "project error: %s\n", error);
        return 1;
    }
    if (!load_settings_or_report(project_root, &settings)) {
        free(project_root);
        return 1;
    }
    if (!zsharp_registry_register_project(project_root, &settings, error,
                                          sizeof(error))) {
        fprintf(stderr, "project error: %s\n", error);
        zsharp_settings_free(&settings);
        free(project_root);
        return 1;
    }
    printf("registered Z# project '%s' at %s (PID %s)\n",
           settings.project_name, project_root, settings.project_id);
    zsharp_settings_free(&settings);
    free(project_root);
    return 0;
}

static int package_command(const char *kind_text, const char *project_path,
                           const char *package_name, unsigned build_target,
                           int include_unbytecoded) {
    char error[512] = {0};
    unsigned char hash[ZSHARP_SHA256_SIZE];
    char hash_hex[ZSHARP_SHA256_SIZE * 2 + 1];
    char *output_path = NULL;
    char *source_output_path = NULL;
    ZSharpPackageKind kind;
    if (strcmp(kind_text, "app") == 0)
        kind = ZSHARP_PACKAGE_APP;
    else if (strcmp(kind_text, "game") == 0)
        kind = ZSHARP_PACKAGE_GAME;
    else if (strcmp(kind_text, "pack") == 0)
        kind = ZSHARP_PACKAGE_PACK;
    else if (strcmp(kind_text, "mod") == 0)
        kind = ZSHARP_PACKAGE_MOD;
    else if (strcmp(kind_text, "dlc") == 0)
        kind = ZSHARP_PACKAGE_DLC;
    else {
        fputs("package error: package type must be app, game, pack, mod, or dlc\n", stderr);
        return 2;
    }
    if ((kind == ZSHARP_PACKAGE_MOD || kind == ZSHARP_PACKAGE_DLC) &&
        (include_unbytecoded || build_target)) {
        fputs("package error: --unbytecode and --target apply to app or game packages\n", stderr);
        return 2;
    }
    if (kind == ZSHARP_PACKAGE_PACK && include_unbytecoded) {
        fputs("package error: pack is always source-only; --unbytecode is not allowed\n", stderr);
        return 2;
    }
    if (kind == ZSHARP_PACKAGE_PACK && build_target != 0) {
        fputs("package error: --target is only available for apps and games\n", stderr);
        return 2;
    }
    if (build_target == ZSHARP_BUILD_UNIVERSAL && kind != ZSHARP_PACKAGE_GAME) {
        fputs("package error: --target universal requires a game package\n", stderr);
        return 2;
    }
    if (!zsharp_package_create_named(project_path, kind, package_name, build_target,
                                     &output_path, error, sizeof(error))) {
        fprintf(stderr, "package error: %s\n", error);
        return 1;
    }
    if (!zsharp_sha256_file(output_path, hash)) {
        fprintf(stderr, "package error: could not verify '%s'\n", output_path);
        free(output_path);
        return 1;
    }
    zsharp_hash_hex(hash, hash_hex);
    printf(kind == ZSHARP_PACKAGE_PACK ? "created source dependency package %s\npackage SHA-256: %s\n" :
           "created bytecoded package %s\nbytecoded package SHA-256: %s\n",
           output_path, hash_hex);
    if (include_unbytecoded) {
        if (!zsharp_package_create_unbytecoded_named(
                project_path, kind, package_name, build_target, &source_output_path,
                error, sizeof(error))) {
            fprintf(stderr, "package error: bytecoded package was created, "
                            "but its unbytecoded companion failed: %s\n",
                    error);
            free(output_path);
            return 1;
        }
        if (!zsharp_sha256_file(source_output_path, hash)) {
            fprintf(stderr, "package error: could not verify '%s'\n",
                    source_output_path);
            free(source_output_path);
            free(output_path);
            return 1;
        }
        zsharp_hash_hex(hash, hash_hex);
        printf("created unbytecoded package %s\n"
               "unbytecoded package SHA-256: %s\n",
               source_output_path, hash_hex);
    }
    free(source_output_path);
    free(output_path);
    return 0;
}

static int show_hub_message(const char *headline, const char *reason) {
    char hub_error[512] = {0};
    if (getenv("ZSHARP_HUB_CONSOLE_ONLY") != NULL) {
        printf("Z# Hub\n%s\n", headline == NULL ? "" : headline);
        if (reason != NULL && reason[0] != '\0') printf("%s\n", reason);
        return 1;
    }
    if (zsharp_window_show_hub(headline, reason, hub_error,
                               sizeof(hub_error))) return 1;
    fprintf(stderr, "Z# Hub\n%s\n", headline == NULL ? "" : headline);
    if (reason != NULL && reason[0] != '\0') fprintf(stderr, "%s\n", reason);
    if (hub_error[0] != '\0')
        fprintf(stderr, "Hub window unavailable: %s\n", hub_error);
    return 0;
}

static void show_app_failure(const char *app_name, const char *reason) {
    size_t length = strlen(app_name == NULL ? "Z# application" : app_name);
    char *headline = (char *)malloc(length + 19);
    if (headline == NULL) {
        show_hub_message("Z# application failed to launch!", reason);
        return;
    }
    snprintf(headline, length + 19, "%s failed to launch!",
             app_name == NULL ? "Z# application" : app_name);
    show_hub_message(headline, reason);
    free(headline);
}

static int version_is_newer_than_runtime(
    const uint32_t version[ZSHARP_VERSION_PART_COUNT]) {
    const uint32_t runtime[ZSHARP_VERSION_PART_COUNT] = {
        ZSHARP_VERSION_MAJOR, ZSHARP_VERSION_MINOR,
        ZSHARP_VERSION_PATCH, ZSHARP_VERSION_REVISION
    };
    size_t index;
    for (index = 0; index < ZSHARP_VERSION_PART_COUNT; index++) {
        if (version[index] > runtime[index]) return 1;
        if (version[index] < runtime[index]) return 0;
    }
    return 0;
}

static void show_outdated_version(
    const uint32_t required[ZSHARP_VERSION_PART_COUNT]) {
    char reason[160];
    snprintf(reason, sizeof(reason),
             "Update to at least %u.%u.%u.%u!",
             required[0], required[1], required[2], required[3]);
    show_hub_message("Outdated Z# Version!", reason);
}

/* Read the design icon from the program we are about to execute. Parsing
 * the startup source again for the launcher and shortcut is unnecessary,
 * especially for bytecode packages. The icon is borrowed until we return. */
static void register_package_desktop(const PackageLaunch *package,
                                     const ZSharpSettings *settings,
                                     const char *root,
                                     const ZSharpProgram *program) {
    if (getenv("ZSHARP_SKIP_DESKTOP_INTEGRATION") != NULL) return;
    const char *legacy = settings->icon == NULL ? window_design_icon(program) : NULL;
    const char *icon = settings->icon != NULL ? settings->icon : legacy;
    char error[512] = {0};
    register_application_icon(settings, root, package->path, ZDESKTOP_APP_PACKAGE, legacy);
    if (package->new_install) {
        char answer[32];
        if (getenv("ZSHARP_SKIP_ASSOCIATION_INSTALL") == NULL &&
            !zsharp_desktop_install_associations(error, sizeof(error)))
            fprintf(stderr, "association warning: %s\n", error);
        printf("Add %s to your desktop? [y/N]: ", package->name);
        fflush(stdout);
        if (fgets(answer, sizeof(answer), stdin) == NULL ||
            (strcmp(answer, "y\n") && strcmp(answer, "y\r\n") &&
             strcmp(answer, "yes\n") && strcmp(answer, "yes\r\n"))) {
            puts("Desktop shortcut skipped.");
            return;
        }
        if (zsharp_desktop_create_shortcut(package->name, package->path, root,
                                           icon, error, sizeof(error))) {
            puts("Desktop shortcut created.");
            return;
        }
    } else if (zsharp_desktop_refresh_shortcut(package->name, package->path,
                                                root, icon, error, sizeof(error))) {
        return;
    }
    fprintf(stderr, "shortcut warning: %s\n", error);
}

static char *find_game_startup_path(const char *project_root, char *error,
                                    size_t error_size) {
    ZSharpSourceList sources;
    char *first_script = NULL;
    size_t index;
    if (!zsharp_project_list_sources(project_root, &sources, error,
                                     error_size))
        return NULL;
    for (index = 0; index < sources.count; index++) {
        ZSharpProgram program;
        ZSharpDiagnostic diagnostic;
        char parse_error[512] = {0};
        if (!zsharp_project_parse_file(sources.items[index], &program,
                                       &diagnostic, parse_error,
                                       sizeof(parse_error))) {
            snprintf(error, error_size, "%s",
                     diagnostic.message[0] != '\0'
                         ? diagnostic.message
                         : parse_error);
            free(first_script);
            zsharp_project_source_list_free(&sources);
            return NULL;
        }
        if (program.script_type == ZSCRIPT_NORMAL &&
            (first_script == NULL ||
             strcmp(sources.items[index], first_script) < 0)) {
            char *replacement = zsharp_copy_text(
                sources.items[index], strlen(sources.items[index]));
            if (replacement == NULL) {
                snprintf(error, error_size, "out of memory");
                zsharp_program_free(&program);
                free(first_script);
                zsharp_project_source_list_free(&sources);
                return NULL;
            }
            free(first_script);
            first_script = replacement;
        }
        zsharp_program_free(&program);
    }
    zsharp_project_source_list_free(&sources);
    if (first_script != NULL) return first_script;
    snprintf(error, error_size,
             "the game package has no zsharp = type.script startup script");
    return NULL;
}

static int register_console(const char *path, const ZSharpSettings *settings, int install) {
    char error[1024] = {0};
    int ok = install
        ? zsharp_cli_install(settings->console_command, settings->project_id, path, error, sizeof(error))
        : zsharp_cli_uninstall(settings->console_command, settings->project_id, path, error, sizeof(error));
    if (!ok) {
        fprintf(stderr, "cli error: %s\n", error);
        return 1;
    }
    if (!install && !zsharp_package_uninstall(path, 0, error, sizeof(error))) {
        fprintf(stderr, "cli error: command removed, cache cleanup failed: %s\n", error);
        return 1;
    }
    printf("%s command '%s'.\n", install ? "Registered" : "Removed", settings->console_command);
    return 0;
}

static int offer_console_install(const char *path, const ZSharpSettings *settings) {
    char prompt[512];
    snprintf(prompt, sizeof(prompt),
             "Register the command '%s' for this account?\n"
             "Only install tools you trust. They can read and create files as you.",
             settings->console_command);
#ifdef _WIN32
    if (!getenv("ZSHARP_HUB_CONSOLE_ONLY") && !GetConsoleWindow()) {
        if (MessageBoxA(NULL, prompt, "Z# Console", MB_YESNO | MB_ICONQUESTION |
                        MB_DEFBUTTON2) != IDYES) return 0;
        int result = register_console(path, settings, 1);
        MessageBoxA(NULL, result ? "Could not register this command. Try zsharp cli install in a terminal for details."
                                 : "Command registered. You can run it from a terminal.",
                    "Z# Console", MB_OK | (result ? MB_ICONERROR : MB_ICONINFORMATION));
        return result;
    }
#endif
    char answer[32];
    printf("%s\nType yes to continue: ", prompt);
    fflush(stdout);
    if (!fgets(answer, sizeof(answer), stdin) || (strcmp(answer, "yes\n") && strcmp(answer, "yes\r\n")))
        return 0;
    return register_console(path, settings, 1);
}

enum ConsoleAction { CONSOLE_INSTALL, CONSOLE_UNINSTALL, CONSOLE_LAUNCH };

static int console_package(const char *path, enum ConsoleAction action,
                           const char *pid, const char *command, int count,
                           const char *const *args) {
    ZSharpPackageInfo info = {0};
    ZSharpSettings settings = {0};
    int new_install = 0, result = 1;
    char error[1024] = {0};
    char *root = NULL, *startup = NULL, *cwd = NULL;
    if (action == CONSOLE_LAUNCH && !(cwd = zsharp_cli_cwd(error, sizeof(error)))) goto done;
    if (!zsharp_package_extract(path, &root, &info, &new_install, error, sizeof(error))) goto done;
    /* Extraction validated the project and startup. Read the metadata again
     * without compiling the program a second time. */
    if (!load_project_settings(root, &settings, 0)) goto done;
    if (info.kind != ZSHARP_PACKAGE_APP || !settings.console_command || !settings.console_startup) {
        snprintf(error, sizeof(error), "expected a .zapp with a Console entry");
        goto release;
    }
    if (action != CONSOLE_UNINSTALL) {
        if (!zsharp_settings_host_allowed(&settings, error, sizeof(error))) goto release;
        if (version_is_newer_than_runtime(settings.zsharp_version)) {
            snprintf(error, sizeof(error), "this console app requires a newer version of Z#");
            goto release;
        }
    }
    if (action != CONSOLE_LAUNCH) {
        result = register_console(path, &settings, action == CONSOLE_INSTALL);
        goto release;
    }
    if (strcmp(command, settings.console_command) || strcmp(pid, settings.project_id)) {
        snprintf(error, sizeof(error), "registered command does not match this package");
        goto release;
    }
    startup = join_project_path(root, info.source_package ? settings.console_startup
                                                          : ZSHARP_PACKAGE_STARTUP_BYTECODE);
    if (!startup) {
        snprintf(error, sizeof(error), "out of memory");
        goto release;
    }
    ZSharpConsole console = {count, args, cwd, 0, 0};
    PackageLaunch package = {path, command, 0, &console};
    result = info.source_package
        ? run_source_command(startup, 0, NULL, 0, 0, 0, &package)
        : run_bytecode_command(startup, 0, NULL, 0, 0, &package);
release:
    zsharp_settings_free(&settings);
done:
    if (*error) fprintf(stderr, "cli error: %s\n", error);
    zsharp_package_info_free(&info);
    free(startup);
    free(root);
    free(cwd);
    return result;
}

static int launch_console_package(const char *path, const char *pid, const char *command,
                                  int count, const char *const *args) {
    return console_package(path, CONSOLE_LAUNCH, pid, command, count, args);
}

static int open_package_command(const char *package_path, int argc,
                                char **argv, int first_option) {
    ZSharpPackageInfo info;
    ZSharpPackageInfo preview;
    ZSharpSettings settings;
    char error[512] = {0};
    char *root = NULL;
    char *startup = NULL;
    char *startup_bytecode = NULL;
    char *app_name;
    ZSharpPackageKind package_kind;
    int native_startup = 0;
    int new_install = 0;
    int result;
    time_t play_started;
    command_failure[0] = '\0';
    if (is_game_addon_file(package_path)) return report_game_addon_launch();
    if (!zsharp_package_read_info(package_path, &preview, error,
                                  sizeof(error))) {
        fprintf(stderr, "package error: %s\n", error);
        zsharp_runtime_report_write(NULL, package_path, error);
        show_app_failure("Z# application", error);
        return 1;
    }
    package_kind = preview.kind;
    if (package_kind == ZSHARP_PACKAGE_PACK) {
        zsharp_package_info_free(&preview);
        fputs("package error: .zpackage dependencies cannot be launched as applications\n", stderr);
        return 1;
    }
    if (package_kind != ZSHARP_PACKAGE_APP && package_kind != ZSHARP_PACKAGE_GAME) {
        zsharp_package_info_free(&preview);
        return report_game_addon_launch();
    }
    app_name = zsharp_copy_text(preview.project_name,
                                strlen(preview.project_name));
    if (app_name == NULL) {
        zsharp_package_info_free(&preview);
        show_app_failure("Z# application", "Out of memory.");
        return 1;
    }
    if (!zsharp_package_extract(package_path, &root, &info, &new_install,
                                error,
                                sizeof(error))) {
        fprintf(stderr, "package error: %s\n", error);
        zsharp_runtime_report_write(preview.project_id, package_path, error);
        zsharp_package_info_free(&preview);
        show_app_failure(app_name, error);
        free(app_name);
        return 1;
    }
    zsharp_package_info_free(&preview);
    if (!load_settings_or_report(root, &settings)) {
        zsharp_runtime_report_write(info.project_id, package_path, command_failure);
        show_app_failure(app_name, command_failure);
        zsharp_package_info_free(&info);
        free(root);
        free(app_name);
        return 1;
    }
    if (!zsharp_settings_host_allowed(&settings,error,sizeof(error))) {
        zsharp_runtime_report_write(info.project_id, package_path, error);
        show_app_failure(app_name,error);fprintf(stderr,"package error: %s\n",error);
        zsharp_settings_free(&settings);zsharp_package_info_free(&info);free(root);free(app_name);return 1;
    }
    if (version_is_newer_than_runtime(settings.zsharp_version)) {
        fprintf(stderr,
                "package error: outdated Z# version; update to at least "
                "%u.%u.%u.%u\n",
                settings.zsharp_version[0], settings.zsharp_version[1],
                settings.zsharp_version[2], settings.zsharp_version[3]);
        show_outdated_version(settings.zsharp_version);
        zsharp_settings_free(&settings);
        zsharp_package_info_free(&info);
        free(root);
        free(app_name);
        return 1;
    }
    if (package_kind == ZSHARP_PACKAGE_APP && settings.console_command) {
        if (argc > first_option) {
            fprintf(stderr, "Install with 'zsharp cli install <file.zapp>', then run '%s' with your arguments.\n",
                    settings.console_command);
            result = 2;
        } else result = offer_console_install(package_path, &settings);
        zsharp_settings_free(&settings);
        zsharp_package_info_free(&info);
        free(root);
        free(app_name);
        return result;
    }
    if (package_kind == ZSHARP_PACKAGE_APP &&
        ((!settings.has_window || settings.window_startup == NULL) &&
         settings.native_target_count == 0)) {
        fprintf(stderr, "package error: package has no startup entry\n");
        zsharp_runtime_report_write(info.project_id, package_path,
                                    "The package has no Window Startup or Native entry.");
        show_app_failure(app_name,
                         "The package has no Window Startup or Native entry.");
        zsharp_settings_free(&settings);
        zsharp_package_info_free(&info);
        free(root);
        free(app_name);
        return 1;
    }
    if (package_kind == ZSHARP_PACKAGE_GAME) {
        startup_bytecode = join_project_path(root, ZSHARP_PACKAGE_STARTUP_BYTECODE);
        if (startup_bytecode != NULL && !info.source_package)
            startup = zsharp_package_startup_source(root, startup_bytecode);
        if (startup == NULL)
            startup = find_game_startup_path(root, error, sizeof(error));
    } else if (settings.native_target_count > 0) {
        const ZSharpNativeTarget *target = zsharp_settings_native_target(
            &settings, runtime_platform_id());
        native_startup = 1;
        if (target == NULL) {
            snprintf(error, sizeof(error),
                     "This native application has no build for %s.",
                     runtime_platform_id());
        } else {
            startup = join_project_path(root, target->start);
        }
    } else {
        startup = join_project_path(root, settings.window_startup);
    }
    if (!native_startup && startup_bytecode == NULL)
        startup_bytecode = join_project_path(
            root, ZSHARP_PACKAGE_STARTUP_BYTECODE);
    printf("opening %s '%s' (%s %u.%u.%u.%u)\n",
           info.kind == ZSHARP_PACKAGE_GAME ? "game" : "app",
           info.project_name, info.project_id, info.version[0], info.version[1],
           info.version[2], info.version[3]);
    if (startup == NULL || (!native_startup && startup_bytecode == NULL)) {
        zsharp_runtime_report_write(info.project_id, package_path,
                                    error[0] ? error : "Out of memory.");
        fprintf(stderr, "package error: %s\n",
                error[0] == '\0' ? "out of memory" : error);
        show_app_failure(app_name,
                         error[0] == '\0' ? "Out of memory." : error);
        zsharp_settings_free(&settings);
        zsharp_package_info_free(&info);
        free(root);
        free(app_name);
        free(startup);
        free(startup_bytecode);
        return 1;
    }
    {
        char registry_error[512] = {0};
        if (!zsharp_registry_remember_package(package_path, &info,
                                              registry_error,
                                              sizeof(registry_error)))
            fprintf(stderr, "Hub warning: %s\n", registry_error);
    }
    PackageLaunch package = {package_path, app_name, new_install, NULL};
    if (native_startup) register_package_desktop(&package, &settings, root, NULL);
    {
        char startup_error[512] = {0};
        if (!zsharp_desktop_apply_startup(&settings, package_path, 1,
                                           startup_error, sizeof(startup_error)))
            fprintf(stderr, "startup warning: %s\n", startup_error);
    }
    zsharp_settings_free(&settings);
    free(root);
    {
        char terminal_error[512] = {0};
        if (!zsharp_terminal_start(info.project_id, terminal_error,
                                   sizeof(terminal_error)))
            fprintf(stderr, "terminal warning: %s\n", terminal_error);
    }
    play_started = time(NULL);
#ifndef _WIN32
    prepare_audio_for_run();
#endif
    package_launch_depth++;
    if (native_startup) {
#ifdef _WIN32
        prepare_audio_for_run();
#endif
        puts("running native startup");
        zsharp_runtime_report_begin(info.project_id, startup);
        result = run_native_startup(startup, argc, argv, first_option);
        zsharp_runtime_report_end(result ? command_failure : NULL);
    } else if (!info.source_package && file_exists(startup_bytecode)) {
        puts("running bytecoded startup");
        result = run_bytecode_command(startup_bytecode, argc, argv,
                                      first_option,
                                      package_kind == ZSHARP_PACKAGE_GAME, &package);
    } else {
        puts("running unbytecoded source startup");
        result = run_source_command(startup, argc, argv, first_option,
                                    package_kind == ZSHARP_PACKAGE_GAME, 0, &package);
    }
    package_launch_depth--;
    finish_audio_for_run();
    free(startup);
    free(startup_bytecode);
    zsharp_terminal_stop();
    if (result != 0)
        show_app_failure(app_name,
                         command_failure[0] == '\0'
                              ? "The application returned a launch error."
                              : command_failure);
    {
        time_t play_finished = time(NULL);
        uint64_t play_seconds = play_finished > play_started
            ? (uint64_t)(play_finished - play_started) : 0;
        char stats_error[512] = {0};
        if (!zsharp_registry_record_play(info.project_id, play_seconds,
                                         (int64_t)play_started, stats_error,
                                         sizeof(stats_error)))
            fprintf(stderr, "Hub playtime warning: %s\n", stats_error);
    }
    zsharp_package_info_free(&info);
    free(app_name);
    return result;
}

static const char *package_filename(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *last = slash;
    if (last == NULL || (backslash != NULL && backslash > last)) last = backslash;
    return last == NULL ? path : last + 1;
}

static int package_name_equals(const char *left, const char *right) {
#ifdef _WIN32
    return _stricmp(left, right) == 0;
#else
    return strcmp(left, right) == 0;
#endif
}

static int terminal_command(const char *package_name) {
    ZSharpInstalledPackageList packages;
    char error[512] = {0};
    const char *project_id = NULL;
    size_t index;
    if (!zsharp_registry_list_packages(&packages, error, sizeof(error))) {
        fprintf(stderr, "terminal error: %s\n", error);
        return 1;
    }
    for (index = 0; index < packages.count; index++) {
        if (package_name_equals(
                package_filename(packages.items[index].package_path),
                package_filename(package_name))) {
            project_id = packages.items[index].project_id;
            break;
        }
    }
    if (project_id == NULL) {
        fprintf(stderr, "terminal error: no installed package named '%s'\n",
                package_name);
        zsharp_registry_package_list_free(&packages);
        return 1;
    }
    if (!zsharp_terminal_attach(project_id, error, sizeof(error))) {
        fprintf(stderr, "terminal error: %s\n", error);
        zsharp_registry_package_list_free(&packages);
        return 1;
    }
    zsharp_registry_package_list_free(&packages);
    return 0;
}

static int uninstall_package_command(const char *package_path) {
    ZSharpPackageInfo info;
    char error[512] = {0};
    char answer[32];
    if (!zsharp_package_read_info(package_path, &info, error, sizeof(error))) {
        fprintf(stderr, "uninstall error: %s\n", error);
        return 1;
    }
    if (info.kind == ZSHARP_PACKAGE_MOD || info.kind == ZSHARP_PACKAGE_DLC) {
        zsharp_package_info_free(&info);
        fputs("uninstall error: use 'zsharp addon remove <game-pid> <mod|dlc> <addon-pid>'\n", stderr);
        return 2;
    }
    printf("Permanently uninstall %s '%s' (%s %u.%u.%u.%u)?\n",
           info.kind == ZSHARP_PACKAGE_GAME ? "game" : "app",
           info.project_name, info.project_id, info.version[0], info.version[1],
           info.version[2], info.version[3]);
    printf("This removes its verified Z# package cache and deletes '%s'.\n",
           package_path);
    fputs("Type yes to continue: ", stdout);
    fflush(stdout);
    if (fgets(answer, sizeof(answer), stdin) == NULL ||
        (strcmp(answer, "yes\n") != 0 && strcmp(answer, "yes\r\n") != 0)) {
        puts("Uninstall cancelled; nothing was deleted.");
        zsharp_package_info_free(&info);
        return 0;
    }
    /* A console command owns a separate installed copy. Inspect the verified
     * settings before deleting the selected archive, after confirmation. */
    if (info.kind == ZSHARP_PACKAGE_APP) {
        ZSharpPackageInfo app = {0};
        char *root = NULL;
        int installed = 0;
        if (!zsharp_package_extract(package_path, &root, &app, &installed, error, sizeof(error))) {
            fprintf(stderr, "uninstall error: %s\n", error);
            zsharp_package_info_free(&info);
            return 1;
        }
        ZSharpSettings settings;
        int ok = load_project_settings(root, &settings, 0);
        if (ok) {
            if (settings.console_command)
                ok = zsharp_cli_uninstall(settings.console_command, settings.project_id, package_path,
                                          error, sizeof(error));
            zsharp_settings_free(&settings);
        }
        free(root);
        zsharp_package_info_free(&app);
        if (!ok) {
            if (*error) fprintf(stderr, "uninstall error: %s\n", error);
            zsharp_package_info_free(&info);
            return 1;
        }
    }
    if (!zsharp_package_uninstall(package_path, 1, error, sizeof(error))) {
        fprintf(stderr, "uninstall error: %s\n", error);
        zsharp_package_info_free(&info);
        return 1;
    }
    error[0] = '\0';
    if (!zsharp_desktop_remove_startup(info.project_id, error, sizeof(error)))
        fprintf(stderr, "startup warning: %s\n", error);
    error[0] = '\0';
    if (!zsharp_registry_forget_package(info.project_id, error,
                                        sizeof(error)))
        fprintf(stderr, "Hub warning: %s\n", error);
    error[0] = '\0';
    if (!zsharp_desktop_remove_shortcut(info.project_name, error,
                                        sizeof(error)))
        fprintf(stderr, "shortcut warning: %s\n", error);
    zsharp_package_info_free(&info);
    puts("Uninstall completed.");
    return 0;
}

static int headless_run_option(int argc, char **argv) {
    if (argc < 4 || strcmp(argv[1], "run") != 0) return 0;
    for (int index = 3; index < argc; index++) {
        if (strcmp(argv[index], "--") == 0) break;
        if (strcmp(argv[index], "--headless") == 0) return index;
        if (strcmp(argv[index], "--provider") == 0) index++;
    }
    return 0;
}

static int pip_command(int count, char **args) {
    char python[4096], helper[4096], error[4096] = {0};
    if (!zsharp_vm_pip_paths(python, sizeof(python), helper, sizeof(helper), error, sizeof(error))) {
        fprintf(stderr, "pip error: %s\n", error);
        return 1;
    }
    /* Pass arguments directly, including version specifiers containing < and >. */
    const char **command = calloc((size_t)count + 5, sizeof(*command));
    if (!command) {
        fputs("pip error: out of memory\n", stderr);
        return 1;
    }
    command[0] = python;
    command[1] = "-I";
    command[2] = "-B";
    command[3] = helper;
    for (int i = 0; i < count; ++i) command[i + 4] = args[i];
    int result = zsharp_run_tool(command, NULL, error, sizeof(error));
    free(command);
    if (result == -1) fprintf(stderr, "pip error: cannot find Python interpreter '%s'\n", python);
    else if (result < 0) fprintf(stderr, "pip error: %s\n", error);
    return result < 0 ? 1 : result;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
#ifdef ZSHARP_RYPE_BETA
    ZSharpUpdatePreferences startup = {0};
    zsharp_rype_initialize(zsharp_update_preferences_load(&startup, NULL, 0) &&
                           startup.beta_updates);
#endif
    if (argc > 2 && !strcmp(argv[1], "package") &&
        (!strcmp(argv[2], "iso") || !strcmp(argv[2], "efi") ||
         (argc == 6 && !strcmp(argv[2], "pack") && !strcmp(argv[5], "--kernel"))))
        return zsharp_kernel_package_command(argc, argv);
    if (argc > 1) {
        if (!strcmp(argv[1], "kernel-emit")) return zsharp_kernel_emit_command(argc, argv);
        if (!strcmp(argv[1], "kernel-settings")) return zsharp_kernel_settings_command(argc, argv);
        if (!strcmp(argv[1], "kernel-dependencies")) return zsharp_kernel_dependencies_command(argc, argv);
        if (!strcmp(argv[1], "kernel-pack")) return zsharp_kernel_pack_command(argc, argv);
    }
    int launched = zsharp_cli_launcher(argc, argv, launch_console_package);
    if (launched >= 0) return launched;
    if (argc == 2 && !strcmp(argv[1], "runtime-info")) {
#ifdef ZSHARP_RYPE_BETA
        puts(zsharp_rype_active()
            ? "ZVM: C23 + RYPE (experimental integer remainder)"
            : "ZVM: C23 (RYPE inactive, beta updates off)");
#elif defined(ZSHARP_RYPE_LOCAL_TRIAL)
        puts("ZVM: C23 + RYPE (local comparison)");
#else
        puts("ZVM: C23");
#endif
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "cli")) {
        if (argc != 4 || (strcmp(argv[2], "install") && strcmp(argv[2], "uninstall")) ||
            !strrchr(argv[3], '.') || strcmp(strrchr(argv[3], '.'), ".zapp")) {
            fputs("usage: zsharp cli <install|uninstall> <file.zapp>\n", stderr);
            return 2;
        }
        return console_package(argv[3], !strcmp(argv[2], "install") ? CONSOLE_INSTALL
                               : CONSOLE_UNINSTALL, NULL, NULL, 0, NULL);
    }
#ifdef _WIN32
    if (argc == 1) {
        DWORD console_processes[2];
        DWORD count = GetConsoleProcessList(console_processes, 2);
        if (count <= 1) {
            HWND console = GetConsoleWindow();
            if (console != NULL) ShowWindow(console, SW_HIDE);
            FreeConsole();
        }
    } else if (argc > 1 && strcmp(argv[1], "update-agent") == 0) {
        HWND console = GetConsoleWindow();
        if (console != NULL) ShowWindow(console, SW_HIDE);
        FreeConsole();
    } else if (argc > 1 && (strcmp(argv[1], "open-desktop") == 0 ||
        strcmp(argv[1], "open") == 0 || strcmp(argv[1], "hub") == 0)) {
        DWORD console_processes[2];
        DWORD count = GetConsoleProcessList(console_processes, 2);
        if (strcmp(argv[1], "open-desktop") == 0 || count <= 1) {
            HWND console = GetConsoleWindow();
            if (console != NULL) ShowWindow(console, SW_HIDE);
            FreeConsole();
        }
    }
#endif
    if (argc > 1 && strcmp(argv[1], "pip") == 0)
        return pip_command(argc - 2, argv + 2);
    int headless_option = headless_run_option(argc, argv);
    if (headless_option != 0) {
        if (!has_source_extension(argv[2])) {
            fputs("error: use 'zsharp run <file.zsharp> --headless' with a source script\n",
                  stderr);
            return 2;
        }
        /* Treat the remaining arguments exactly as regular run options. */
        memmove(&argv[headless_option], &argv[headless_option + 1],
                (size_t)(argc - headless_option) * sizeof(*argv));
        return run_source_command(argv[2], argc - 1, argv, 3, 0, 1, NULL);
    }
    if (!(argc > 1 && (strcmp(argv[1], "associate") == 0 ||
                       strcmp(argv[1], "update") == 0 ||
                       strcmp(argv[1], "call") == 0 ||
                       strcmp(argv[1], "update-agent") == 0)))
        zsharp_update_check_start();
    if (argc > 1 && strcmp(argv[1], "update-agent") == 0)
        return zsharp_update_agent_run();
    if (argc == 1) {
        char association_error[512] = {0};
        if (!zsharp_desktop_install_associations(association_error,
                                                  sizeof(association_error)))
            fprintf(stderr, "association warning: %s\n", association_error);
        char hub_error[512] = {0};
        if (zsharp_hub_show(hub_error, sizeof(hub_error))) return 0;
        fprintf(stderr, "Hub error: %s\n", hub_error);
        return 1;
    }
    if (strcmp(argv[1], "--version") == 0) {
#ifdef ZSHARP_BETA_RELEASE_VERSION
        puts("Z# " ZSHARP_BETA_RELEASE_VERSION);
#else
        printf("Z# %d.%d.%d.%d\n", ZSHARP_VERSION_MAJOR,
               ZSHARP_VERSION_MINOR, ZSHARP_VERSION_PATCH,
               ZSHARP_VERSION_REVISION);
#endif
        return 0;
    }
    if (strcmp(argv[1], "game-info") == 0) {
        printf("Z# game runtime: %s\n",
               zsharp_game_runtime_available() ? "available" : "unavailable");
        printf("Renderer: %s\n", zsharp_game_runtime_backend());
        printf("Dependency: zsharpgame:" ZSHARP_GAME_DEPENDENCY_VERSION "\n");
        return zsharp_game_runtime_available() ? 0 : 1;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        print_help();
        return 0;
    }
    if (strcmp(argv[1], "hub") == 0) {
        char error[512] = {0};
        int ok;
        if (argc == 2) ok = zsharp_hub_show(error, sizeof(error));
        else if (argc == 3 && strcmp(argv[2], "list") == 0)
            ok = zsharp_hub_list(error, sizeof(error));
        else if (argc == 4 && strcmp(argv[2], "add") == 0)
            ok = zsharp_hub_add(argv[3], error, sizeof(error));
        else if (argc == 4 && strcmp(argv[2], "remove") == 0)
            ok = zsharp_hub_remove(argv[3], error, sizeof(error));
        else if (argc == 3 && strcmp(argv[2], "shortcut") == 0) {
            ok = zsharp_desktop_create_hub_shortcut(error, sizeof(error));
            if (ok) puts("Z# Hub desktop shortcut is ready.");
        }
        else {
            fputs("error: use 'zsharp hub [list|add <file.zapp|file.zgame>|remove <PID>|shortcut]'\n",
                  stderr);
            return 2;
        }
        if (!ok) fprintf(stderr, "Hub error: %s\n", error);
        return ok ? 0 : 1;
    }
    if (strcmp(argv[1], "terminal") == 0) {
        if (argc != 3 || strcmp(argv[2], "exit") == 0) {
            fputs("error: use 'zsharp terminal <file.zapp|file.zgame>'\n",
                  stderr);
            return 2;
        }
        return terminal_command(argv[2]);
    }
    if (strcmp(argv[1], "update") == 0) {
        char error[512] = {0};
        if (argc != 2) {
            fputs("error: use 'zsharp update'\n", stderr);
            return 2;
        }
        if (!zsharp_update_now(error, sizeof(error))) {
            fprintf(stderr, "update error: %s\n", error);
            return 1;
        }
        puts("The Z# updater started. This runtime will now close so it can be updated.");
        return 0;
    }
    if (strcmp(argv[1], "publish") == 0) {
        char error[512] = {0};
        if (argc != 2 && argc != 3) {
            fputs("error: use 'zsharp publish [repository]'\n", stderr);
            return 2;
        }
        if (!zsharp_publisher_run(argc == 3 ? argv[2] : NULL,
                                  error, sizeof(error))) {
            fprintf(stderr, "publish error: %s\n", error);
            return 1;
        }
        return 0;
    }
    if (strcmp(argv[1], "associate") == 0) {
        char error[512] = {0};
        if (!zsharp_desktop_install_associations(error, sizeof(error))) {
            fprintf(stderr, "association error: %s\n", error);
            return 1;
        }
#ifdef _WIN32
        if (!zsharp_update_agent_register(error, sizeof(error))) {
            fprintf(stderr, "update agent error: %s\n", error);
            return 1;
        }
        if (!zsharp_update_agent_start())
            fputs("update agent warning: it will start at your next sign-in\n",
                  stderr);
        else
            puts("Z# will check for updates from the system tray at sign-in.");
#endif
        puts("Z# now opens .zapp and .zgame files for this user.");
        return 0;
    }
    if (is_game_addon_file(argv[1])) return report_game_addon_launch();
    if (is_package_file(argv[1])) {
        return open_package_command(argv[1], argc, argv, 2);
    }
    if (strcmp(argv[1], "check") == 0) {
        if (argc != 3) {
            fputs("error: use 'zsharp check <file.zsharp>'\n", stderr);
            return 2;
        }
        return is_settings_file(argv[2])
            ? check_settings_command(argv[2])
            : check_command(argv[2]);
    }
    if (strcmp(argv[1], "compile") == 0) {
        if (argc != 5 || strcmp(argv[3], "-o") != 0) {
            fputs("error: use 'zsharp compile <file.zsharp> -o <output.zbc>'\n",
                  stderr);
            return 2;
        }
        return compile_command(argv[2], argv[4]);
    }
    if (strcmp(argv[1], "compileccpp") == 0) {
        char error[1024] = {0};
        unsigned target = 0;
        if (argc == 6 && strcmp(argv[4], "--target") == 0 &&
            strcmp(argv[5], "SXR") == 0) {
            target = ZSHARP_BUILD_SXR;
        } else if (argc != 4) {
            fputs("error: use 'zsharp compileccpp <project> \"<source-list>\" [--target SXR]\n'\n",
                  stderr);
            return 2;
        }
        if (!zsharp_compile_ccpp(argv[2], argv[3], target, error, sizeof(error))) {
            fprintf(stderr, "compileccpp error: %s\n", error);
            return 1;
        }
        return 0;
    }
    if (strcmp(argv[1], "addon") == 0)
        return zsharp_addon_command(argc - 2, argv + 2);
    if (strcmp(argv[1], "package") == 0) {
        int include_unbytecoded = 0;
        unsigned build_target = 0;
        if (argc < 5) {
            fputs("error: use 'zsharp package <app|game|pack|mod|dlc|iso|efi> <project> <filename>'\n", stderr);
            return 2;
        }
        for (int index = 5; index < argc; index++) {
            if (!include_unbytecoded && strcmp(argv[index], "--unbytecode") == 0) {
                include_unbytecoded = 1;
            } else if (build_target == 0 && strcmp(argv[index], "--target") == 0) {
                if (index + 1 == argc) {
                    fputs("package error: --target requires SXR, Android or universal\n", stderr);
                    return 2;
                }
                const char *target_name = argv[++index];
                if (strcmp(target_name, "SXR") == 0) build_target = ZSHARP_BUILD_SXR;
                else if (strcmp(target_name, "Android") == 0) build_target = ZSHARP_BUILD_ANDROID;
                else if (strcmp(target_name, "universal") == 0) build_target = ZSHARP_BUILD_UNIVERSAL;
                else {
                    fprintf(stderr, "package error: unsupported target '%s' (supported targets: SXR, Android, universal)\n",
                            target_name);
                    return 2;
                }
            } else {
                fprintf(stderr, "package error: invalid or repeated package option '%s'\n", argv[index]);
                return 2;
            }
        }
        return package_command(argv[2], argv[3], argv[4], build_target,
                               include_unbytecoded);
    }
    if (strcmp(argv[1], "open") == 0 ||
        strcmp(argv[1], "open-desktop") == 0) {
        if (argc >= 3 && is_game_addon_file(argv[2])) return report_game_addon_launch();
        if (argc < 3 || !is_package_file(argv[2])) {
            fputs("error: use 'zsharp open <file.zapp|file.zgame>'\n", stderr);
            return 2;
        }
        return open_package_command(argv[2], argc, argv, 3);
    }
    if (strcmp(argv[1], "uninstall") == 0) {
        if (argc == 3 && is_game_addon_file(argv[2])) {
            fputs("uninstall error: use 'zsharp addon remove <game-pid> <mod|dlc> <addon-pid>'\n", stderr);
            return 2;
        }
        if (argc != 3 || !is_package_file(argv[2])) {
            fputs("error: use 'zsharp uninstall <file.zapp|file.zgame>'\n",
                  stderr);
            return 2;
        }
        return uninstall_package_command(argv[2]);
    }
    if (strcmp(argv[1], "project") == 0) {
        if (argc != 3) {
            fputs("error: use 'zsharp project <project-directory|project.zsettings>'\n",
                  stderr);
            return 2;
        }
        return project_command(argv[2]);
    }
    if (strcmp(argv[1], "check-bytecode") == 0) {
        if (argc != 3) {
            fputs("error: use 'zsharp check-bytecode <file.zbc>'\n", stderr);
            return 2;
        }
        return check_bytecode_command(argv[2]);
    }
    if (strcmp(argv[1], "call") == 0) return call_command(argc, argv);
    if (strcmp(argv[1], "run") == 0) {
        if (argc < 3) {
            fputs("error: use 'zsharp run <file.zsharp|file.zapp|file.zgame>'\n",
                  stderr);
            return 2;
        }
        if (is_game_addon_file(argv[2])) return report_game_addon_launch();
        if (is_package_file(argv[2]))
            return open_package_command(argv[2], argc, argv, 3);
        if (is_settings_file(argv[2])) {
            fputs("error: project.zsettings cannot be run directly; use "
                  "'zsharp package app <project> <filename>' and then "
                  "'zsharp run <file.zapp>'\n",
                  stderr);
            return 2;
        }
        return run_source_command(argv[2], argc, argv, 3, 0, 0, NULL);
    }
    if (strcmp(argv[1], "run-bytecode") == 0) {
        if (argc < 3) {
            fputs("error: use 'zsharp run-bytecode <file.zbc>'\n", stderr);
            return 2;
        }
        return run_bytecode_command(argv[2], argc, argv, 3, 0, NULL);
    }
    fprintf(stderr, "error: unknown command '%s'\n", argv[1]);
    print_help();
    return 2;
}
