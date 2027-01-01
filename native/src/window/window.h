#ifndef ZSHARP_WINDOW_H
#define ZSHARP_WINDOW_H

#include "language/bytecode.h"

#include <stddef.h>
#include <stdint.h>

typedef enum ZSharpWindowValueType {
    ZWINDOW_VALUE_TEXT = ZUI_PROPERTY_TEXT,
    ZWINDOW_VALUE_STATUS = ZUI_PROPERTY_STATUS,
    ZWINDOW_VALUE_COLOR = ZUI_PROPERTY_COLOR,
    ZWINDOW_VALUE_MEASUREMENT = ZUI_PROPERTY_MEASUREMENT,
    ZWINDOW_VALUE_IDENTIFIER = ZUI_PROPERTY_IDENTIFIER
} ZSharpWindowValueType;

typedef enum ZSharpWindowReadType {
    ZWINDOW_READ_TEXT = 1,
    ZWINDOW_READ_NUMBER = 2,
    ZWINDOW_READ_STATUS = 3
} ZSharpWindowReadType;

typedef enum ZSharpApplicationQuitMode {
    ZAPPLICATION_QUIT_REGULAR = 0,
    ZAPPLICATION_QUIT_TRAY = 1
} ZSharpApplicationQuitMode;

struct ZSharpPlacementScript;

typedef struct ZSharpActivePlacement {
    const struct ZSharpPlacementScript *script;
    size_t object_index;
    uint64_t scene_generation;
    uint64_t placement_generation;
} ZSharpActivePlacement;

typedef struct ZSharpWindowRuntime {
    void *state;
    int (*set_property)(void *state, const char *path,
                        ZSharpWindowValueType value_type,
                        const char *text_value, ZSharpUIUnit unit,
                        char *error, size_t error_size);
    int (*get_property)(void *state, const char *path,
                        ZSharpWindowReadType *value_type,
                        char **text_value, char *error, size_t error_size);
    int (*owns_property)(void *state, const char *path);
    int (*wait)(void *state, const char *milliseconds,
                char *error, size_t error_size);
    int (*is_cancelled)(void *state);
    void (*request_close)(void *state);
    /* Called on the script thread before loading/executing its task. */
    void (*begin_task)(void *state);
    int (*request_quit)(void *state, ZSharpApplicationQuitMode mode,
                        char *error, size_t error_size);
    /* Available to game scripts after the initial scene has loaded. */
    int (*scene_generation)(void *state, uint64_t *generation);
    int (*wait_scene_change)(void *state, uint64_t after, const ZSharpActivePlacement *placement,
                             char *error, size_t error_size);
    int (*active_placements)(void *state, ZSharpActivePlacement **items,
                             size_t *count, char *error, size_t error_size);
    int (*placement_active)(void *state, const ZSharpActivePlacement *placement);
    int (*get_placement_property)(void *state, const ZSharpActivePlacement *placement,
                                  const char *field, ZSharpWindowReadType *type, char **text,
                                  char *error, size_t error_size);
    int (*set_placement_property)(void *state, const ZSharpActivePlacement *placement,
                                  const char *field, ZSharpWindowValueType type, const char *value,
                                  char *error, size_t error_size);
    int (*prepare_audio)(void *state, char *error, size_t error_size);
    /* Wake the UI dispatcher after task cleanup or a window timer expires. */
    void (*task_finished)(void *state);
    /* Commands are scoped to the native window that owns this script task. */
    int (*window_command)(void *state, const char *operation, int *status,
                          char *error, size_t error_size);
} ZSharpWindowRuntime;

/* All entries belong to the same application. The desktop backend attaches
 * runtimes before starting scripts and retains them until workers stop. */
typedef struct ZSharpWindowEntry {
    ZSharpProgram *program;
    const ZSharpWindowRuntime *runtime;
} ZSharpWindowEntry;

typedef int (*ZSharpWindowCallback)(void *user_data, const char *target,
                                    const ZSharpWindowRuntime *runtime,
                                    char *error, size_t error_size);

#define ZSHARP_WINDOW_PROJECT_STARTS "@zsharp-project-starts"
#define ZSHARP_WINDOW_PLACEMENT_STARTS "@zsharp-placement-starts"
#define ZSHARP_WINDOW_TASKS_STOP "@zsharp-tasks-stop"
#define ZSHARP_WINDOW_TASKS_REAP "@zsharp-tasks-reap"
#define ZSHARP_WINDOW_FULLSCREEN_ON "@zsharp-fullscreen-on"
#define ZSHARP_WINDOW_FULLSCREEN_OFF "@zsharp-fullscreen-off"

int zsharp_window_run(ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size);

int zsharp_window_run_group(ZSharpWindowEntry *entries, size_t count,
                            const char *project_root,
                            ZSharpWindowCallback callback, void *user_data,
                            char *error, size_t error_size);

int zsharp_window_show_hub(const char *headline, const char *reason,
                           char *error, size_t error_size);

#endif
