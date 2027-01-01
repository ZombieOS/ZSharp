#include "android/player_runtime.h"
#include "projects/project.h"
#include "vm/vm.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "%s:%d: %s failed: %s\n", __FILE__, __LINE__, #test, message); \
    exit(1); \
} } while (0)

static char message[1024];
static int launches;

static void check_module(const char *root, const char *name, const char *id) {
    char *path = NULL;
    ZSharpProgram module;
    CHECK(zsharp_project_find_source(root, name, &path, message, sizeof(message)));
    CHECK(zsharp_player_read_module(path, &module, message, sizeof(message)));
    CHECK(!strcmp(module.source_name, name));
    CHECK(!strcmp(module.project_id, id));
    CHECK(!strcmp(module.source_path, path + strlen(root) + 1));
    zsharp_program_free(&module);
    free(path);
}

static void *check_callback(void *data) {
    const char *root = data;
    char *path = NULL;
    char file[512];
    ZSharpProgram module;
    check_module(root, "Nested", "probe");
    char *dependency = zsharp_project_dependency_root(root, "shared", message, sizeof(message));
    CHECK(dependency);
    CHECK(zsharp_project_find_source(dependency, "Library", &path, message, sizeof(message)));
    CHECK(zsharp_player_read_module(path, &module, message, sizeof(message)));
    CHECK(!strcmp(module.project_id, "shared"));
    zsharp_program_free(&module);
    free(path);
    free(dependency);
    path = NULL;
    CHECK(!zsharp_project_find_source(root, "Bad", &path, message, sizeof(message)));
    snprintf(file, sizeof(file), "%s/Bad.zsharp", root);
    CHECK(!zsharp_player_read_module(file, &module, message, sizeof(message)));
    CHECK(strstr(message, "excluded"));
    snprintf(file, sizeof(file), "%s/../Main.zsharp", root);
    CHECK(!zsharp_player_read_module(file, &module, message, sizeof(message)));
    return NULL;
}

/* Stop at the VM boundary and exercise its callback loader with real sources. */
int zsharp_vm_run(ZSharpProgram *program, const char *root, char *error, size_t error_size) {
    (void)error;
    (void)error_size;
    ++launches;
    if (!strcmp(program->project_id, "pocket_counter")) {
        CHECK(program->script_type == ZSCRIPT_WINDOW && program->has_window);
        CHECK(!strcmp(program->source_name, "Startup"));
        check_module(root, "Actions", "pocket_counter");
    } else {
        CHECK(program->script_type == ZSCRIPT_GAME);
        CHECK(!strcmp(program->source_name, "Main"));
        if (!strcmp(program->project_id, "beacon_relay")) {
            check_module(root, "Rules", "beacon_relay");
        } else {
            pthread_t callback;
            CHECK(!pthread_create(&callback, NULL, check_callback, (void *)root));
            CHECK(!pthread_join(callback, NULL));
        }
    }
    return 1;
}

static void write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    CHECK(file && fputs(text, file) >= 0);
    CHECK(!fclose(file));
}

int main(int argc, char **argv) {
    CHECK(argc == 3);
    CHECK(zsharp_player_launch(argv[1], "pocket_counter", "1.0.0.0", ZSHARP_PACKAGE_APP, 1, message, sizeof(message)));
    CHECK(zsharp_player_launch(argv[2], "beacon_relay", "1.0.0.0", ZSHARP_PACKAGE_GAME, 1, message, sizeof(message)));
    CHECK(!zsharp_player_launch(argv[1], "pocket_counter", "9.0.0.0", ZSHARP_PACKAGE_APP, 1, message, sizeof(message)));
    CHECK(!zsharp_player_launch(argv[1], "pocket_counter", "1.0.0.0", ZSHARP_PACKAGE_APP, 0, message, sizeof(message)));
    char dir[] = "/tmp/zsharp-player-XXXXXX";
    CHECK(mkdtemp(dir) && !chdir(dir) && !mkdir("Scripts", 0700));
    write_text("project.zsettings", "zsharp = type.settings\nProject: \"Probe\":\nPID: \"probe\":\n"
        "Version: [1.0.0.0]:\nAuthors: [\"Z# Tests\"]:\nDescription: \"Loader\":\nZSharp: [1.5.0.0]:\n"
        "Dependencies (\n zsharpgame:1.0.0.1\n shared:1.0.0.0\n):\nWindow (\n StartScene: \"Game.zscene\":\n):\n");
    CHECK(!mkdir("Dependencies", 0700) && !mkdir("Dependencies/shared", 0700));
    CHECK(!mkdir("Dependencies/shared/1.0.0.0", 0700));
    write_text("Dependencies/shared/1.0.0.0/project.zsettings",
        "zsharp = type.settings\nProject: \"Shared\":\nPID: \"shared\":\nVersion: [1.0.0.0]:\n"
        "Authors: [\"Z# Tests\"]:\nDescription: \"Dependency\":\nZSharp: [1.5.0.0]:\nDependencies ():\n");
    write_text("Dependencies/shared/1.0.0.0/Library.zsharp", "zsharp = type.script\nnoticed room Library[] ()\n");
    write_text("Main.zsharp", "zsharp = type.script\nnoticed room Main[] ()\n");
    write_text("Scripts/Nested.zsharp", "zsharp = type.script\nnoticed room Nested[] ()\n");
    write_text("Bad.zsharp", "invalid source");
    write_text(".zattributes", "Bad.zsharp zsharp-exclude-build=(Android)\n");
    CHECK(zsharp_player_launch(dir, "probe", "1.0.0.0", ZSHARP_PACKAGE_GAME, 1, message, sizeof(message)));
    CHECK(access(".ztemp", F_OK) && !unlink(".zattributes"));
    CHECK(!zsharp_player_launch(dir, "probe", "1.0.0.0", ZSHARP_PACKAGE_GAME, 1, message, sizeof(message)));
    CHECK(strstr(message, "Bad.zsharp:"));
    write_text("Bad.zsharp", "zsharp = type.script\nnoticed room Bad[] (\n import c:probe.C.Utilities():\n"
        " noticed brain Start[] (\n  number Total = Function.call(c:C.Utilities:add[20, 22]):\n )\n)\n");
    CHECK(!zsharp_player_launch(dir, "probe", "1.0.0.0", ZSHARP_PACKAGE_GAME, 1, message, sizeof(message)));
    CHECK(strstr(message, "foreign-language feature unavailable"));
#if ZSHARP_GEN2_PREVIEW
    write_text("Bad.zsharp", "zsharp = type.script\nnoticed room Bad[] (\n import ryp:probe.Rype.Utilities():\n)\n");
    CHECK(!zsharp_player_launch(dir, "probe", "1.0.0.0", ZSHARP_PACKAGE_GAME, 1, message, sizeof(message)));
    CHECK(strstr(message, "RYPE imports are unavailable"));
#endif
    CHECK(launches == 3);
    CHECK(!unlink("Dependencies/shared/1.0.0.0/Library.zsharp"));
    CHECK(!unlink("Dependencies/shared/1.0.0.0/project.zsettings"));
    CHECK(!rmdir("Dependencies/shared/1.0.0.0") && !rmdir("Dependencies/shared") && !rmdir("Dependencies"));
    CHECK(!unlink("Main.zsharp") && !unlink("Scripts/Nested.zsharp") && !rmdir("Scripts"));
    CHECK(!unlink("Bad.zsharp") && !unlink("project.zsettings") && !chdir("/") && !rmdir(dir));
    return 0;
}
