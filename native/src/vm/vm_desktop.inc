/* Included by vm.c. A window group owns its subscriptions and at most one
 * sleeping timer worker. Only the normal UI dispatch path starts script tasks. */
#define DESKTOP_TARGET_SIZE 1024

typedef struct FullscreenBinding {
    const ZSharpWindowRuntime *runtime;
    int changing;
    char target[DESKTOP_TARGET_SIZE];
    struct FullscreenBinding *next;
} FullscreenBinding;

typedef struct DesktopEvents {
    FullscreenBinding *bindings;
    const ZSharpWindowRuntime *timer_window;
    uint64_t due_us;
    char timer_target[DESKTOP_TARGET_SIZE];
    int started, stopping, ready;
#ifdef _WIN32
    HANDLE worker, wake, timer;
#else
    pthread_t worker;
    pthread_cond_t wake;
#endif
} DesktopEvents;

#ifdef _WIN32
static SRWLOCK desktop_lock = SRWLOCK_INIT;
#define DESKTOP_LOCK() AcquireSRWLockExclusive(&desktop_lock)
#define DESKTOP_UNLOCK() ReleaseSRWLockExclusive(&desktop_lock)
static HANDLE desktop_create_timer(void) {
    /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION may be absent from older SDKs. */
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x2, TIMER_MODIFY_STATE | SYNCHRONIZE);
    return timer ? timer : CreateWaitableTimerW(NULL, FALSE, NULL);
}

static int desktop_arm_timer(HANDLE timer, uint64_t us) {
    LARGE_INTEGER relative;
    relative.QuadPart = -(LONGLONG)(us * 10);
    return timer && SetWaitableTimer(timer, &relative, 0, NULL, NULL, FALSE);
}
#else
static pthread_mutex_t desktop_lock = PTHREAD_MUTEX_INITIALIZER;
#define DESKTOP_LOCK() pthread_mutex_lock(&desktop_lock)
#define DESKTOP_UNLOCK() pthread_mutex_unlock(&desktop_lock)
#endif

static uint64_t desktop_clock_us(void) {
#ifdef _WIN32
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart / freq.QuadPart) * 1000000 +
        (uint64_t)(now.QuadPart % freq.QuadPart) * 1000000 / freq.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
#endif
}

static int desktop_delay(RuntimeModuleCache *cache, uint64_t us,
                         char *error, size_t error_size) {
    uint64_t end = desktop_clock_us() + us;
    for (;;) {
        uint64_t now = desktop_clock_us();
        if (now >= end) return 1;
        uint64_t left = end - now;
        if (cache->window_runtime) {
            if (system_cancelled(cache) || (cache->placement &&
                !cache->window_runtime->placement_active(cache->window_runtime->state, cache->placement))) {
                snprintf(error, error_size, "window task stopped");
                return 0;
            }
            if (left > 20000) left = 20000;
        }
#ifdef ZSHARP_NATIVE_WEB
        if (cache->web_request) {
            if (zsharp_web_request_expired(cache->web_request)) {
                snprintf(error, error_size, "HTTP request deadline exceeded");
                return 0;
            }
            if (left > 10000) left = 10000;
        }
#endif
#ifdef _WIN32
        if (!cache->delay_timer) cache->delay_timer = desktop_create_timer();
        if (!desktop_arm_timer(cache->delay_timer, left) ||
            WaitForSingleObject(cache->delay_timer, INFINITE) != WAIT_OBJECT_0) {
            snprintf(error, error_size, "could not wait for Timer.afterMs");
            return 0;
        }
#else
        struct timespec interval = {(time_t)(left / 1000000), (long)(left % 1000000) * 1000};
        if (nanosleep(&interval, NULL) != 0 && errno != EINTR) {
            snprintf(error, error_size, "could not wait for Timer.afterMs");
            return 0;
        }
#endif
    }
}

static int desktop_validate_target(ZSharpProgram *program, ZSharpRoom *caller,
    const char *root, const RuntimeValue *value, int coverage, char *out,
    char *error, size_t error_size) {
    ZSharpInstruction target = {0};
    ZSharpProgram other = {0}, *source = program;
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic = {0};
    char buffer[DESKTOP_TARGET_SIZE], *path = NULL;
    int ok = 0;
    if ((value->type != ZVALUE_TEXT && value->type != ZVALUE_FUNCTION) ||
        !zsharp_call_target_decode(value->text, &target, buffer, sizeof(buffer), error, error_size) ||
        target.operand || !root) {
        snprintf(error, error_size, "expected a local File:Room:Brain callback");
        return 0;
    }
    if (!window_stem_matches(program->source_name, target.call_file, strlen(target.call_file))) {
        zsharp_settings_init(&settings);
        int authorized = zsharp_settings_load(root, &settings, &diagnostic, error, error_size) &&
            zsharp_project_authorize_call(program, &settings, caller, &target, error, error_size);
        zsharp_settings_free(&settings);
        if (!authorized) return 0;
        if (!zsharp_project_find_source(root, target.call_file, &path, error, error_size) ||
            !read_runtime_module(path, &other, error, error_size)) goto done;
        source = &other;
    }
    ZSharpRoom *room = find_room(source, target.call_room);
    ZSharpFunction *fn = room ? find_function(room, target.call_function) : NULL;
    if (!fn || room->visibility != ZVISIBILITY_NOTICED || !fn->is_public ||
        fn->is_horde || fn->return_type != ZRETURN_VOID ||
        fn->parameter_count != (coverage ? 2u : 0u) ||
        (coverage && (fn->parameters[0].type != ZVALUE_TEXT || fn->parameters[1].type != ZVALUE_STATUS))) {
        snprintf(error, error_size, "callback '%s' must be a noticed brain%s in a noticed room",
                 value->text, coverage ? "[text Panel, status CoveredNow]" : "[]");
        goto done;
    }
    /* Decoding only changes the two separators, so this fits in the same buffer. */
    snprintf(out, DESKTOP_TARGET_SIZE, "%s:%s:%s", target.call_file, target.call_room, target.call_function);
    ok = 1;
done:
    free(path);
    zsharp_program_free(&other);
    return ok;
}

static void desktop_wake(DesktopEvents *events) {
    if (!events->started) return;
#ifdef _WIN32
    SetEvent(events->wake);
#else
    pthread_cond_signal(&events->wake);
#endif
}

#ifdef _WIN32
static DWORD WINAPI desktop_timer_main(void *data)
#else
static void *desktop_timer_main(void *data)
#endif
{
    DesktopEvents *events = data;
    DESKTOP_LOCK();
    while (!events->stopping) {
        int armed = events->timer_window && !events->ready;
        uint64_t now = desktop_clock_us();
        if (armed && now >= events->due_us) {
            const ZSharpWindowRuntime *window = events->timer_window;
            events->ready = 1;
            DESKTOP_UNLOCK();
            window->task_finished(window->state);
            DESKTOP_LOCK();
            continue;
        }
#ifdef _WIN32
        HANDLE waiters[] = {events->wake, events->timer};
        uint64_t us = armed ? events->due_us - now : 0;
        int precise = armed && desktop_arm_timer(events->timer, us);
        DESKTOP_UNLOCK();
        WaitForMultipleObjects(precise ? 2 : 1, waiters, FALSE,
                               armed && !precise ? (DWORD)((us + 999) / 1000) : INFINITE);
        DESKTOP_LOCK();
#else
        if (!armed) {
            pthread_cond_wait(&events->wake, &desktop_lock);
        } else {
#ifdef __APPLE__
            uint64_t us = events->due_us - now;
            struct timespec interval = {(time_t)(us / 1000000), (long)(us % 1000000) * 1000};
            pthread_cond_timedwait_relative_np(&events->wake, &desktop_lock, &interval);
#else
            uint64_t us = events->due_us;
            struct timespec until = {(time_t)(us / 1000000), (long)(us % 1000000) * 1000};
            pthread_cond_timedwait(&events->wake, &desktop_lock, &until);
#endif
        }
#endif
    }
    DESKTOP_UNLOCK();
    return 0;
}

static int desktop_timer_start(DesktopEvents *events) {
#ifdef _WIN32
    events->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!events->wake) return 0;
    events->timer = desktop_create_timer();
    events->worker = CreateThread(NULL, 0, desktop_timer_main, events, 0, NULL);
    if (!events->worker) {
        CloseHandle(events->wake);
        if (events->timer) CloseHandle(events->timer);
        return 0;
    }
#else
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr)) return 0;
    int err = 0;
#ifndef __APPLE__
    err = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#endif
    if (!err) err = pthread_cond_init(&events->wake, &attr);
    pthread_condattr_destroy(&attr);
    if (err) return 0;
    if (pthread_create(&events->worker, NULL, desktop_timer_main, events)) {
        pthread_cond_destroy(&events->wake);
        return 0;
    }
#endif
    events->started = 1;
    return 1;
}

/* Stop while backend state is still valid. Script workers may still be
 * unwinding. Do not accept a new schedule while waiting for them to exit. */
static void desktop_events_stop(DesktopEvents *events) {
    if (!events) return;
    DESKTOP_LOCK();
    events->stopping = 1;
    int join = events->started;
    desktop_wake(events);
    events->started = 0;
    DESKTOP_UNLOCK();
    if (!join) return;
#ifdef _WIN32
    WaitForSingleObject(events->worker, INFINITE);
    CloseHandle(events->worker);
    CloseHandle(events->wake);
    if (events->timer) CloseHandle(events->timer);
#else
    pthread_join(events->worker, NULL);
    pthread_cond_destroy(&events->wake);
#endif
}

static void desktop_events_destroy(DesktopEvents *events) {
    desktop_events_stop(events);
    while (events->bindings) {
        FullscreenBinding *old = events->bindings;
        events->bindings = old->next;
        free(old);
    }
}

static int desktop_take_event(DesktopEvents *events, const ZSharpWindowRuntime *runtime,
                              int coverage, char *target) {
    if (!events || !runtime) return 0;
    int found = 0;
    DESKTOP_LOCK();
    if (coverage) {
        for (FullscreenBinding *b = events->bindings; b; b = b->next) {
            if (b->runtime != runtime || !*b->target) continue;
            strcpy(target, b->target);
            found = 1;
            break;
        }
    } else if (events->ready && events->timer_window == runtime) {
        strcpy(target, events->timer_target);
        events->timer_window = NULL;
        events->ready = 0;
        found = 1;
    }
    DESKTOP_UNLOCK();
    return found;
}

#ifdef _WIN32
static int desktop_watch(DesktopEvents *events, const ZSharpWindowRuntime *runtime,
                         const char *target, char *error, size_t error_size) {
    int status = 0;
    if (!events) {
        snprintf(error, error_size, "fullscreen events require a desktop window");
        return 0;
    }
    /* Separate rooms can target the same panel. Serialize registration
     * without holding a lock during synchronous UI dispatch. */
    DESKTOP_LOCK();
    FullscreenBinding *b = events->bindings;
    while (b && b->runtime != runtime) b = b->next;
    if (b && b->changing) {
        DESKTOP_UNLOCK();
        snprintf(error, error_size, "fullscreen subscription is already changing");
        return 0;
    }
    if (!b && !target) { DESKTOP_UNLOCK(); return 1; }
    if (!b) {
        b = calloc(1, sizeof(*b));
        if (!b) { DESKTOP_UNLOCK(); snprintf(error, error_size, "out of memory"); return 0; }
        b->runtime = runtime;
        b->next = events->bindings;
        events->bindings = b;
    }
    b->changing = 1;
    if (target) strcpy(b->target, target);
    DESKTOP_UNLOCK();
    int ok = runtime->window_command(runtime->state, target ? "watchFullscreen" : "unwatchFullscreen",
                                     &status, error, error_size);
    DESKTOP_LOCK();
    b->changing = 0;
    if ((target && !ok) || (!target && ok)) {
        FullscreenBinding **link = &events->bindings;
        while (*link && *link != b) link = &(*link)->next;
        if (*link) *link = b->next;
        free(b);
    }
    DESKTOP_UNLOCK();
    return ok;
}
#endif

static int desktop_result(RuntimeHeap *heap, RuntimeValue *result, ZSharpValueType type,
                          const char *text, char *error, size_t error_size) {
    const char *copy = heap_add_text(heap, zsharp_copy_text(text, strlen(text)));
    if (!copy) { snprintf(error, error_size, "out of memory"); return 0; }
    result->type = type;
    if (type == ZVALUE_TEXT) result->text = copy;
    else result->number_text = copy;
    return 1;
}

static int desktop_timer(const ZSharpSystemOperation *op, const RuntimeValue *args,
    RuntimeHeap *heap, RuntimeModuleCache *cache, ZSharpProgram *program, ZSharpRoom *caller,
    const char *root, RuntimeValue *result, char *error, size_t error_size) {
    if (!strcmp(op->name, "Timer.monotonicMs")) {
        uint64_t us = desktop_clock_us();
        char value[40];
        snprintf(value, sizeof(value), "%llu.%03u", (unsigned long long)(us / 1000), (unsigned)(us % 1000));
        return desktop_result(heap, result, ZVALUE_NUMBER, value, error, error_size);
    }
    int cancel = !strcmp(op->name, "Timer.cancel");
    uint64_t us = 0;
    if (!cancel) {
        char *end = NULL;
        const char *text = args->type == ZVALUE_NUMBER ? args->number_text : NULL;
        double ms = text ? strtod(text, &end) : -1;
        if (!text || end == text || *end || !isfinite(ms) || ms < 0 || ms > 604800000) {
            snprintf(error, error_size, "%s expects a number from 0 to 604800000 milliseconds", op->name);
            return 0;
        }
        us = (uint64_t)ceil(ms * 1000);
        if (!strcmp(op->name, "Timer.afterMs")) return desktop_delay(cache, us, error, error_size);
    }
    DesktopEvents *events = (cache->interop_owner ? cache->interop_owner : cache)->desktop_events;
    const ZSharpWindowRuntime *runtime = cache->window_runtime;
    if (!events || !runtime || !runtime->task_finished) {
        snprintf(error, error_size, "%s requires a running native desktop window", op->name);
        return 0;
    }
    char target[DESKTOP_TARGET_SIZE];
    if (!cancel && !desktop_validate_target(program, caller, root, args + 1, 0, target, error, error_size))
        return 0;
    DESKTOP_LOCK();
    int ok = !events->stopping && (cancel || events->started || desktop_timer_start(events));
    if (ok) {
        events->ready = 0;
        events->timer_window = cancel ? NULL : runtime;
        if (!cancel) {
            strcpy(events->timer_target, target);
            events->due_us = desktop_clock_us() + us;
        }
        desktop_wake(events);
    }
    DESKTOP_UNLOCK();
    if (!ok) snprintf(error, error_size, "window timer is unavailable or stopping");
    return ok;
}

#if !defined(__ANDROID__) && !defined(ZSHARP_PLAYER_ONLY)
static int desktop_hardware(const ZSharpSystemOperation *op, const RuntimeValue *args,
    RuntimeHeap *heap, RuntimeModuleCache *owner, RuntimeValue *result, char *error, size_t error_size) {
    const char *field = op->name + sizeof("Hardware.") - 1;
    int check = !strcmp(field, "available");
    if (check) {
        if (args->type != ZVALUE_TEXT || !args->text) {
            snprintf(error, error_size, "Hardware.available expects a counter name as text");
            return 0;
        }
        field = args->text;
    }
    DESKTOP_LOCK();
    if (!owner->hardware) owner->hardware = zsharp_hardware_create();
    ZSharpHardwareStats *stats = owner->hardware;
    DESKTOP_UNLOCK();
    if (!stats) { snprintf(error, error_size, "could not initialize hardware sampler"); return 0; }
    char value[64];
    int available = zsharp_hardware_read(stats, field, value, sizeof(value));
    if (check) {
        result->type = ZVALUE_STATUS;
        result->number = available;
        return 1;
    }
    return desktop_result(heap, result, op->result, available ? value :
                          (op->result == ZVALUE_TEXT ? "" : "-1"), error, error_size);
}
#endif
