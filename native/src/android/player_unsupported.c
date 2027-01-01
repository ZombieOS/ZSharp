#include "desktop/desktop_api.h"
#include "interop/interop_process.h"
#include "media/speech_input.h"

#include <stdio.h>

static void report_unsupported_worker(char *error, size_t error_size) {
    snprintf(error, error_size, "External workers are unavailable in this player.");
}

int zsharp_desktop_action(const char *operation, const char *const *args,
    size_t count, char *error, size_t error_size) {
    (void)operation; (void)args; (void)count;
    snprintf(error, error_size, "Desktop features are unavailable in this player.");
    return 0;
}

int zsharp_desktop_apply_startup(const ZSharpSettings *settings,
    const char *entry_path, int entry_kind, char *error, size_t error_size) {
    (void)settings; (void)entry_path; (void)entry_kind; (void)error; (void)error_size;
    return 1;
}

int zsharp_desktop_remove_startup(const char *project_id, char *error, size_t error_size) {
    (void)project_id; (void)error; (void)error_size;
    return 1;
}

ZSharpInteropProcess *zsharp_interop_process_start(const char *const *argv,
    const char *directory, char *error, size_t error_size) {
    (void)argv; (void)directory;
    report_unsupported_worker(error, error_size);
    return NULL;
}

int zsharp_interop_process_write(ZSharpInteropProcess *process, const char *line,
    unsigned timeout_ms, ZSharpInteropCancelled cancelled, void *context,
    char *error, size_t error_size) {
    (void)process; (void)line; (void)timeout_ms; (void)cancelled; (void)context;
    report_unsupported_worker(error, error_size);
    return 0;
}

char *zsharp_interop_process_read(ZSharpInteropProcess *process,
    unsigned timeout_ms, ZSharpInteropCancelled cancelled, void *context,
    char *error, size_t error_size) {
    (void)process; (void)timeout_ms; (void)cancelled; (void)context;
    report_unsupported_worker(error, error_size);
    return NULL;
}

void zsharp_interop_process_destroy(ZSharpInteropProcess *process) {
    (void)process;
}

int zsharp_speech_worker_run_stream(ZSharpSpeechWorker **worker,
    const char *python, const char *helper,
    const char *const *arguments, size_t argument_count,
    ZSharpSpeechWorkerFrame frame, void *frame_context,
    unsigned int timeout_ms, ZSharpSpeechCancelled cancelled, void *context,
    char *error, size_t error_size) {
    (void)worker; (void)python; (void)helper; (void)arguments; (void)argument_count;
    (void)frame; (void)frame_context; (void)timeout_ms; (void)cancelled; (void)context;
    report_unsupported_worker(error, error_size);
    return 0;
}

void zsharp_speech_worker_destroy(ZSharpSpeechWorker *worker) {
    (void)worker;
}

int zsharp_speech_input_run(const char *python, const char *helper,
    const char *const *arguments, size_t argument_count,
    unsigned int timeout_ms, ZSharpSpeechCancelled cancelled, void *context,
    char *error, size_t error_size) {
    (void)python; (void)helper; (void)arguments; (void)argument_count;
    (void)timeout_ms; (void)cancelled; (void)context;
    report_unsupported_worker(error, error_size);
    return 0;
}

void zsharp_speech_input_shutdown(void) {}
