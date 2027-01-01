#include "window.h"
#include "desktop/app_icon.h"

#include "paint.h"
#include "window_runtime.h"
#include "window_layout.h"

#if defined(__APPLE__)

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef void *MacId;
typedef void *MacClass;
typedef void *MacSelector;
typedef void (*MacImp)(void);

typedef struct MacPoint { double x, y; } MacPoint;
typedef struct MacSize { double width, height; } MacSize;
typedef struct MacRect { MacPoint origin; MacSize size; } MacRect;
typedef struct MacRange { unsigned long location, length; } MacRange;

typedef struct MacApi {
    void *appkit;
    void *objc;
    void *dispatch;
    MacClass (*get_class)(const char *);
    MacSelector (*selector)(const char *);
    void *message;
    void *message_stret;
    MacClass (*allocate_class_pair)(MacClass, const char *, size_t);
    int (*add_method)(MacClass, MacSelector, MacImp, const char *);
    void (*register_class_pair)(MacClass);
    void (*rect_fill)(MacRect);
    void *main_queue;
    void (*dispatch_async_f)(void *, void *, void (*)(void *));
    void (*dispatch_sync_f)(void *, void *, void (*)(void *));
} MacApi;

struct MacWindowState;

/* AppKit has a single main run loop. All entries and their targets are kept
 * alive until the shared VM has finished joining its callback threads. */
typedef struct MacWindowGroup {
    struct MacWindowState *windows;
    size_t count;
    size_t open_count;
    int stopping;
} MacWindowGroup;

typedef struct MacControl {
    MacId widget;
    MacId input_view;
    MacId left_gesture;
    MacId right_gesture;
    ZSharpUIElement *element;
    MacRect frame;
    double opacity;
    int laid_out;
    int hidden;
    int image_loaded;
    int is_image_input;
    int is_multiline;
    struct MacWindowState *state;
} MacControl;

typedef struct MacWindowState {
    MacApi api;
    MacWindowGroup *group;
    ZSharpProgram *program;
    const char *project_root;
    ZSharpWindowCallback callback;
    void *callback_data;
    MacId application;
    MacId window;
    MacId target;
    MacId scroll_view;
    MacId content;
    MacId tray_bar;
    MacId tray_item;
    MacId tray_menu;
    int tray_hidden;
    int no_activate;
    int positioning;
    int ready;
    MacControl *controls;
    size_t control_count;
    double scale;
    double layout_width;
    double layout_height;
    MacSize document_size;
    char callback_error[512];
    ZSharpWindowRuntime runtime;
    volatile int closing;
    volatile int pending_requests;
} MacWindowState;

typedef struct MacPropertyRequest {
    MacWindowState *state;
    const char *path;
    ZSharpWindowValueType value_type;
    const char *text_value;
    ZSharpUIUnit unit;
    int result;
    char error[512];
} MacPropertyRequest;

typedef struct MacReadRequest {
    MacWindowState *state;
    const char *path;
    ZSharpWindowReadType value_type;
    char *text_value;
    int result;
    char error[512];
} MacReadRequest;

typedef struct MacQuitRequest {
    MacWindowState *state;
    int result;
    char error[512];
} MacQuitRequest;

static MacWindowGroup *active_group;
static void layout_controls(MacWindowState *state);
static void mac_tray_dispose(MacWindowState *state);
static void position_window_from_design(MacWindowState *state);
static int mac_window_cancelled(void *data);

static MacWindowState *state_for_target(MacId target) {
    if (!target || !active_group) return NULL;
    for (size_t i = 0; i < active_group->count; ++i)
        if (active_group->windows[i].target == target)
            return &active_group->windows[i];
    return NULL;
}

static MacSelector selector(MacApi *api, const char *name) {
    return api->selector(name);
}

static MacId send_id(MacApi *api, MacId object, const char *name) {
    return ((MacId (*)(MacId, MacSelector))api->message)(
        object, selector(api, name));
}

static MacWindowState *state_for_view(MacId view) {
    if (!view || !active_group) return NULL;
    MacId window = send_id(&active_group->windows[0].api, view, "window");
    if (!window) return NULL;
    for (size_t i = 0; i < active_group->count; ++i)
        if (active_group->windows[i].window == window)
            return &active_group->windows[i];
    return NULL;
}

static MacId send_id_id(MacApi *api, MacId object, const char *name,
                        MacId value) {
    return ((MacId (*)(MacId, MacSelector, MacId))api->message)(
        object, selector(api, name), value);
}

static MacId send_id_text(MacApi *api, MacId object, const char *name,
                          const char *value) {
    return ((MacId (*)(MacId, MacSelector, const char *))api->message)(
        object, selector(api, name), value);
}

static void send_void(MacApi *api, MacId object, const char *name) {
    ((void (*)(MacId, MacSelector))api->message)(object, selector(api, name));
}

static int send_bool(MacApi *api, MacId object, const char *name) {
    return ((signed char (*)(MacId, MacSelector))api->message)(
        object, selector(api, name)) != 0;
}

static void send_void_id(MacApi *api, MacId object, const char *name,
                         MacId value) {
    ((void (*)(MacId, MacSelector, MacId))api->message)(
        object, selector(api, name), value);
}

static int send_bool_id(MacApi *api, MacId object, const char *name,
                        MacId value) {
    return ((int (*)(MacId, MacSelector, MacId))api->message)(
        object, selector(api, name), value);
}

static void send_void_bool(MacApi *api, MacId object, const char *name,
                           int value) {
    ((void (*)(MacId, MacSelector, signed char))api->message)(
        object, selector(api, name), (signed char)(value != 0));
}

static void send_void_integer(MacApi *api, MacId object, const char *name,
                              unsigned long value) {
    ((void (*)(MacId, MacSelector, unsigned long))api->message)(
        object, selector(api, name), value);
}

static void send_void_rect(MacApi *api, MacId object, const char *name,
                           MacRect value) {
    ((void (*)(MacId, MacSelector, MacRect))api->message)(
        object, selector(api, name), value);
}

static void send_void_size(MacApi *api, MacId object, const char *name,
                           MacSize value) {
    ((void (*)(MacId, MacSelector, MacSize))api->message)(
        object, selector(api, name), value);
}

static double send_double(MacApi *api, MacId object, const char *name) {
    return ((double (*)(MacId, MacSelector))api->message)(
        object, selector(api, name));
}

static long send_long(MacApi *api, MacId object, const char *name) {
    return ((long (*)(MacId, MacSelector))api->message)(
        object, selector(api, name));
}

static int responds_to(MacApi *api, MacId object, const char *name) {
    return ((signed char (*)(MacId, MacSelector, MacSelector))api->message)(
        object, selector(api, "respondsToSelector:"), selector(api, name)) != 0;
}

static const char *send_utf8(MacApi *api, MacId object) {
    return ((const char *(*)(MacId, MacSelector))api->message)(
        object, selector(api, "UTF8String"));
}

static MacRect send_rect(MacApi *api, MacId object, const char *name) {
    MacRect result;
#if defined(__x86_64__)
    ((void (*)(MacRect *, MacId, MacSelector))api->message_stret)(
        &result, object, selector(api, name));
#else
    result = ((MacRect (*)(MacId, MacSelector))api->message)(
        object, selector(api, name));
#endif
    return result;
}

static MacRange send_range(MacApi *api, MacId object, const char *name) {
    return ((MacRange (*)(MacId, MacSelector))api->message)(
        object, selector(api, name));
}

static MacId send_id_integer(MacApi *api, MacId object, const char *name,
                             unsigned long value) {
    return ((MacId (*)(MacId, MacSelector, unsigned long))api->message)(
        object, selector(api, name), value);
}

static MacId ns_string(MacApi *api, const char *text) {
    return send_id_text(api, (MacId)api->get_class("NSString"),
                        "stringWithUTF8String:", text == NULL ? "" : text);
}

static int mac_api_load(MacApi *api, char *error, size_t error_size) {
    memset(api, 0, sizeof(*api));
    api->appkit = dlopen(
        "/System/Library/Frameworks/AppKit.framework/AppKit",
        RTLD_NOW | RTLD_GLOBAL);
    api->objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW | RTLD_GLOBAL);
    api->dispatch = dlopen("/usr/lib/system/libdispatch.dylib",
                           RTLD_NOW | RTLD_GLOBAL);
    if (api->dispatch == NULL)
        api->dispatch = dlopen("/usr/lib/libSystem.B.dylib",
                               RTLD_NOW | RTLD_GLOBAL);
    if (api->appkit == NULL || api->objc == NULL || api->dispatch == NULL) {
        snprintf(error, error_size, "could not load the macOS AppKit runtime");
        return 0;
    }
    *(void **)(&api->get_class) = dlsym(api->objc, "objc_getClass");
    *(void **)(&api->selector) = dlsym(api->objc, "sel_registerName");
    api->message = dlsym(api->objc, "objc_msgSend");
    api->message_stret = dlsym(api->objc, "objc_msgSend_stret");
    *(void **)(&api->allocate_class_pair) =
        dlsym(api->objc, "objc_allocateClassPair");
    *(void **)(&api->add_method) = dlsym(api->objc, "class_addMethod");
    *(void **)(&api->register_class_pair) =
        dlsym(api->objc, "objc_registerClassPair");
    *(void **)(&api->rect_fill) = dlsym(api->appkit, "NSRectFill");
    /* dispatch_get_main_queue() is an inline accessor for this object. */
    api->main_queue = dlsym(api->dispatch, "_dispatch_main_q");
    *(void **)(&api->dispatch_async_f) =
        dlsym(api->dispatch, "dispatch_async_f");
    *(void **)(&api->dispatch_sync_f) =
        dlsym(api->dispatch, "dispatch_sync_f");
    if (api->get_class == NULL || api->selector == NULL ||
        api->message == NULL || api->allocate_class_pair == NULL ||
        api->add_method == NULL || api->register_class_pair == NULL ||
        api->rect_fill == NULL || api->main_queue == NULL ||
        api->dispatch_async_f == NULL || api->dispatch_sync_f == NULL
#if defined(__x86_64__)
        || api->message_stret == NULL
#endif
        ) {
        snprintf(error, error_size,
                 "the macOS Objective-C runtime is missing required symbols");
        return 0;
    }
    return 1;
}

static void mac_api_close(MacApi *api) {
    if (api->dispatch != NULL) dlclose(api->dispatch);
    if (api->objc != NULL) dlclose(api->objc);
    if (api->appkit != NULL) dlclose(api->appkit);
    memset(api, 0, sizeof(*api));
}

static ZSharpUIProperty *property(ZSharpUIElement *element, const char *name) {
    size_t index;
    for (index = 0; index < element->property_count; index++)
        if (strcmp(element->properties[index].name, name) == 0)
            return &element->properties[index];
    return NULL;
}

static ZSharpUIElement *design_element(ZSharpWindow *window) {
    size_t index;
    for (index = 0; index < window->element_count; index++)
        if (window->elements[index].type == ZUI_DESIGN)
            return &window->elements[index];
    return NULL;
}

static int status_property(ZSharpUIElement *element, const char *name,
                           int fallback) {
    ZSharpUIProperty *value = property(element, name);
    return value == NULL ? fallback : value->status_value;
}

static char *path_join(const char *root, const char *relative) {
    size_t a = strlen(root), b = strlen(relative);
    if (relative[0] == '/') return zsharp_copy_text(relative, b);
    int slash = a != 0 && root[a - 1] != '/';
    char *result = (char *)malloc(a + (size_t)slash + b + 1);
    if (result == NULL) return NULL;
    memcpy(result, root, a);
    if (slash) result[a++] = '/';
    memcpy(result + a, relative, b + 1);
    return result;
}

static MacId ns_color(MacApi *api, const char *text, const char *fallback) {
    uint32_t rgb;
    unsigned char alpha;
    double red, green, blue;
    if (!zsharp_color_parse(text, &rgb, &alpha) &&
        !zsharp_color_parse(fallback, &rgb, &alpha)) return NULL;
    red = ((rgb >> 16) & 255) / 255.0;
    green = ((rgb >> 8) & 255) / 255.0;
    blue = (rgb & 255) / 255.0;
    return ((MacId (*)(MacId, MacSelector, double, double, double, double))
        api->message)((MacId)api->get_class("NSColor"),
                      selector(api, "colorWithRed:green:blue:alpha:"),
                      red, green, blue, alpha / 255.0);
}

static double points(const ZSharpUIProperty *value, double scale,
                     double fallback) {
    double parsed;
    if (value == NULL || value->text_value == NULL) return fallback;
    parsed = strtod(value->text_value, NULL);
    return value->unit == ZUI_UNIT_ZU ? parsed * 4.0 : parsed / scale;
}

static double text_size(const char *variant) {
    if (variant == NULL || strcmp(variant, "paragraph") == 0) return 14.0;
    if (strcmp(variant, "subheader") == 0) return 18.0;
    if (strcmp(variant, "header") == 0) return 24.0;
    if (strcmp(variant, "subtitle") == 0) return 30.0;
    return 38.0;
}

static MacId system_font(MacApi *api, double size, int bold) {
    return ((MacId (*)(MacId, MacSelector, double))api->message)(
        (MacId)api->get_class("NSFont"),
        selector(api, bold ? "boldSystemFontOfSize:" : "systemFontOfSize:"),
        size);
}

static void update_input(MacWindowState *state, MacControl *control) {
    ZSharpUIProperty *contents = property(control->element, "contents");
    MacId value;
    const char *text;
    char *copy;
    if (contents == NULL || control->is_image_input) return;
    value = send_id(&state->api,
                    control->input_view == NULL ? control->widget
                                                : control->input_view,
                    control->is_multiline ? "string" : "stringValue");
    text = value == NULL ? "" : send_utf8(&state->api, value);
    if (text == NULL) text = "";
    copy = zsharp_copy_text(text, strlen(text));
    if (copy == NULL) return;
    free(contents->text_value);
    contents->text_value = copy;
}

static void sync_inputs(MacWindowState *state) {
    size_t index;
    for (index = 0; index < state->control_count; index++)
        if (state->controls[index].element->type == ZUI_TEXT_INPUT)
            update_input(state, &state->controls[index]);
}

static void show_alert(MacWindowState *state, const char *headline,
                       const char *reason) {
    MacApi *api = &state->api;
    MacId alert = send_id(api, (MacId)api->get_class("NSAlert"), "alloc");
    alert = send_id(api, alert, "init");
    send_void_id(api, alert, "setMessageText:", ns_string(api, headline));
    if (reason != NULL && reason[0] != '\0')
        send_void_id(api, alert, "setInformativeText:", ns_string(api, reason));
    send_long(api, alert, "runModal");
    send_void(api, alert, "release");
}

static MacControl *find_control(MacWindowState *state, MacId sender,
                                int gesture) {
    size_t index;
    for (index = 0; index < state->control_count; index++) {
        if ((!gesture && (state->controls[index].widget == sender ||
                          state->controls[index].left_gesture == sender)) ||
            (gesture && state->controls[index].right_gesture == sender))
            return &state->controls[index];
    }
    return NULL;
}

static void run_target(MacWindowState *state, MacControl *control,
                       const char *name) {
    ZSharpUIProperty *target;
    sync_inputs(state);
    target = property(control->element, name);
    if (target == NULL || target->text_value == NULL ||
        target->text_value[0] == '\0') return;
    state->callback_error[0] = '\0';
    if (!state->callback(state->callback_data, target->text_value,
                         &state->runtime,
                         state->callback_error,
                         sizeof(state->callback_error)))
        show_alert(state, "Z# callback error",
                   state->callback_error[0] == '\0'
                       ? "The Z# callback failed."
                       : state->callback_error);
}

static void choose_image(MacWindowState *state, MacControl *control) {
    MacApi *api = &state->api;
    MacId panel = send_id(api, (MacId)api->get_class("NSOpenPanel"),
                          "openPanel");
    if (panel != NULL && send_long(api, panel, "runModal") == 1) {
        MacId url = send_id(api, panel, "URL");
        MacId path = url == NULL ? NULL : send_id(api, url, "path");
        const char *text = path == NULL ? NULL : send_utf8(api, path);
        ZSharpUIProperty *contents = property(control->element, "contents");
        if (text != NULL && contents != NULL) {
            char *copy = zsharp_copy_text(text, strlen(text));
            if (copy != NULL) {
                free(contents->text_value);
                contents->text_value = copy;
                send_void_id(api, control->widget, "setTitle:",
                             ns_string(api, text));
            }
        }
    }
}

static const char *mac_edge(MacWindowState *state) {
    ZSharpUIProperty *edge = property(design_element(&state->program->window), "edge");
    return edge && edge->text_value && strcmp(edge->text_value, "none")
        ? edge->text_value : NULL;
}

/* NSScreen.screens[0] is the menu-bar display. mainScreen instead tracks
 * the key window. Re-fetch screens because AppKit replaces them on hotplug. */
static MacId mac_screen(MacWindowState *state, int use_current, int *index,
                        int *count, MacRect *primary) {
    MacApi *api = &state->api;
    MacId screens = send_id(api, (MacId)api->get_class("NSScreen"), "screens");
    long n = send_long(api, screens, "count");
    if (n <= 0) return NULL;
    MacId first = send_id_integer(api, screens, "objectAtIndex:", 0);
    ZSharpUIProperty *monitor = property(design_element(&state->program->window), "monitor");
    long number = monitor && monitor->text_value ? strtol(monitor->text_value, NULL, 10) : 1;
    if (use_current && state->window) {
        MacId current = send_id(api, state->window, "screen");
        if (current) {
            long match = ((long (*)(MacId, MacSelector, MacId))api->message)(
                screens, selector(api, "indexOfObject:"), current);
            if (match >= 0 && match < n) number = match + 1;
        }
    }
    if (number < 1 || number > n) number = 1;
    if (count) *count = (int)n;
    if (index) *index = (int)number;
    if (primary) *primary = send_rect(api, first, "frame");
    return number == 1 ? first :
        send_id_integer(api, screens, "objectAtIndex:", (unsigned long)(number - 1));
}

static double mac_screen_scale(MacApi *api, MacId screen) {
    double scale = send_double(api, screen, "backingScaleFactor");
    return scale > 0.0 ? scale : 1.0;
}

static int mac_monitor_value(MacWindowState *state, const char *op, int *value) {
    int number, count;
    MacRect primary;
    MacId screen = mac_screen(state, 1, &number, &count, &primary);
    if (!screen) return 0;
    double scale = mac_screen_scale(&state->api, screen);
    if (!strcmp(op, "monitorCount")) *value = count;
    else if (!strcmp(op, "monitor")) *value = number;
    else if (!strcmp(op, "dpi")) *value = (int)lround(96.0 * scale);
    else {
        int work = !strncmp(op, "work", 4);
        if (!work && strncmp(op, "monitor", 7)) return 0;
        const char *field = op + (work ? 4 : 7);
        MacRect frame = send_rect(&state->api, screen, work ? "visibleFrame" : "frame");
        /* AppKit uses points and a bottom-left origin. The Z# monitor API
         * returns backing pixels measured from the primary display's top left. */
        double points;
        if (!strcmp(field, "X")) points = frame.origin.x - primary.origin.x;
        else if (!strcmp(field, "Y")) points = primary.origin.y + primary.size.height
            - frame.origin.y - frame.size.height;
        else if (!strcmp(field, "Width")) points = frame.size.width;
        else if (!strcmp(field, "Height")) points = frame.size.height;
        else return 0;
        *value = (int)lround(points * scale);
    }
    return 1;
}

static void mac_show_window(MacWindowState *state, int activate) {
    MacApi *api = &state->api;
    if (send_bool(api, state->window, "isMiniaturized"))
        send_void_id(api, state->window, "deminiaturize:", NULL);
    if (state->no_activate) {
        send_void(api, state->window, "orderFrontRegardless");
    } else if (activate) {
        send_void_id(api, state->window, "makeKeyAndOrderFront:", NULL);
        send_void_bool(api, state->application, "activateIgnoringOtherApps:", 1);
    } else {
        send_void_id(api, state->window, "orderFront:", NULL);
    }
}

static int mac_command_ui(MacWindowState *state, const char *op, int *status) {
    MacApi *api = &state->api;
    MacId window = state->window;
    if (!window || mac_window_cancelled(state)) return 0;
    int minimized = send_bool(api, window, "isMiniaturized");
    *status = 0;
    if (!strcmp(op, "isVisible"))
        *status = send_bool(api, window, "isVisible");
    else if (!strcmp(op, "show")) {
        state->tray_hidden = 0;
        mac_show_window(state, 1);
    } else if (!strcmp(op, "hide")) {
        state->tray_hidden = 0;
        send_void_id(api, window, "orderOut:", NULL);
    } else if (!strcmp(op, "isFocused"))
        *status = send_bool(api, window, "isKeyWindow");
    else if (!strcmp(op, "isMaximized"))
        *status = !minimized && send_bool(api, window, "isZoomed");
    else if (!strcmp(op, "isMinimized"))
        *status = minimized;
    else if (!strcmp(op, "close"))
        send_void(api, window, "close");
    else if (!strcmp(op, "minimize"))
        send_void_id(api, window, "miniaturize:", NULL);
    else if (!strcmp(op, "restore")) {
        if (minimized) send_void_id(api, window, "deminiaturize:", NULL);
        else if (send_bool(api, window, "isZoomed"))
            send_void_id(api, window, "zoom:", NULL);
    } else if (!strcmp(op, "maximize") || !strcmp(op, "toggleMaximize")) {
        if (!status_property(design_element(&state->program->window), "scalable", 1)) return 1;
        if (minimized) send_void_id(api, window, "deminiaturize:", NULL);
        if ((!minimized && !strcmp(op, "toggleMaximize")) || !send_bool(api, window, "isZoomed"))
            send_void_id(api, window, "zoom:", NULL);
    } else return mac_monitor_value(state, op, status);
    return 1;
}

typedef struct MacCommandRequest {
    MacWindowState *state;
    const char *operation;
    int *status, result;
} MacCommandRequest;

static void mac_apply_command(void *data) {
    MacCommandRequest *request = data;
    request->result = mac_command_ui(request->state, request->operation, request->status);
}

/* Keep worker requests on their stack. The group drains any dispatch that
 * crossed the cancellation boundary before joining workers on the UI thread. */
static void mac_dispatch(MacWindowState *state, void *data, void (*apply)(void *)) {
    if (pthread_main_np()) {
        apply(data);
    } else {
        __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_SEQ_CST);
        if (!mac_window_cancelled(state))
            state->api.dispatch_sync_f(state->api.main_queue, data, apply);
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
    }
}

static int mac_window_command(void *data, const char *op, int *status,
                              char *error, size_t error_size) {
    MacWindowState *state = data;
    MacCommandRequest request = {state, op, status, 0};
    mac_dispatch(state, &request, mac_apply_command);
    if (request.result) return 1;
    snprintf(error, error_size, "Window.%s failed or the window is closing", op);
    return 0;
}

static void mac_action(MacId target, MacSelector command, MacId sender) {
    MacControl *control;
    MacWindowState *state = state_for_target(target);
    (void)command;
    if (!state || mac_window_cancelled(state)) return;
    control = find_control(state, sender, 0);
    if (control == NULL) return;
    if (control->is_image_input) {
        choose_image(state, control);
    } else if (control->element->type == ZUI_DROPDOWN) {
        ZSharpUIProperty *selected = property(control->element, "selected");
        MacId title = send_id(&state->api, control->widget,
                              "titleOfSelectedItem");
        const char *value = title == NULL ? NULL :
            send_utf8(&state->api, title);
        if (selected != NULL && value != NULL) {
            char *copy = zsharp_copy_text(value, strlen(value));
            if (copy != NULL) {
                free(selected->text_value);
                selected->text_value = copy;
            }
        }
        run_target(state, control, "change");
    } else {
        ZSharpUIProperty *role = property(control->element, "windowControl");
        ZSharpUIProperty *left = property(control->element, "left");
        if (role && role->text_value && (!left || !left->text_value || !*left->text_value)) {
            int ignored;
            mac_command_ui(control->state, !strcmp(role->text_value, "maximize")
                ? "toggleMaximize" : role->text_value, &ignored);
            return;
        }
        run_target(state, control, "left");
    }
}

static void mac_right_action(MacId target, MacSelector command, MacId sender) {
    MacControl *control;
    MacWindowState *state = state_for_target(target);
    (void)command;
    if (!state || mac_window_cancelled(state)) return;
    control = find_control(state, sender, 1);
    if (control != NULL) run_target(state, control, "right");
}

static int mac_window_cancelled(void *data) {
    MacWindowState *state = (MacWindowState *)data;
    return __atomic_load_n(&state->closing, __ATOMIC_SEQ_CST) != 0;
}

static void mac_stop_loop(MacWindowGroup *group) {
    if (group->stopping) return;
    group->stopping = 1;
    MacWindowState *first = group->windows;
    MacApi *api = &first->api;
    send_void_id(api, first->application, "stop:", NULL);
    /* stop: only takes effect after an event. Last-close requests can come
     * from a timer or the main dispatch queue while AppKit is otherwise idle. */
    MacId event = ((MacId (*)(MacId, MacSelector, unsigned long, MacPoint,
        unsigned long, double, long, MacId, short, long, long))api->message)(
            (MacId)api->get_class("NSEvent"),
            selector(api, "otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:"),
            15, (MacPoint){0, 0}, 0, 0, 0, NULL, 0, 0, 0);
    if (event) ((void (*)(MacId, MacSelector, MacId, signed char))api->message)(
        first->application, selector(api, "postEvent:atStart:"), event, 1);
}

static void mac_close_group(void *data) {
    MacWindowState *state = data;
    MacWindowGroup *group = state->group;
    for (size_t i = 0; i < group->count; ++i) {
        MacWindowState *other = &group->windows[i];
        if (!mac_window_cancelled(other)) send_void(&other->api, other->window, "close");
    }
}

/* Runtime failures and Application.Quit end the application. Window.close
 * goes through the individual window delegate instead. */
static void mac_window_request_close(void *data) {
    if (data) mac_dispatch(data, data, mac_close_group);
}

static void mac_reap_tasks(void *data) {
    MacWindowState *state = data;
    if (!mac_window_cancelled(state) &&
        !state->callback(state->callback_data, ZSHARP_WINDOW_TASKS_REAP,
                         &state->runtime, state->callback_error,
                         sizeof(state->callback_error)))
        show_alert(state, "Z# callback error", state->callback_error);
    __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
}

static void mac_task_finished(void *data) {
    MacWindowState *state = data;
    __atomic_add_fetch(&state->pending_requests, 1, __ATOMIC_SEQ_CST);
    if (!mac_window_cancelled(state))
        state->api.dispatch_async_f(state->api.main_queue, state, mac_reap_tasks);
    else
        __atomic_sub_fetch(&state->pending_requests, 1, __ATOMIC_ACQ_REL);
}

static void mac_tray_dispose(MacWindowState *state) {
    MacId bar = state->tray_bar, item = state->tray_item;
    MacId menu = state->tray_menu;
    state->tray_bar = NULL;
    state->tray_item = NULL;
    state->tray_menu = NULL;
    if (item != NULL) {
        send_void_id(&state->api, item, "setMenu:", NULL);
        if (bar != NULL)
            send_void_id(&state->api, bar, "removeStatusItem:", item);
        send_void(&state->api, item, "release");
    }
    if (menu != NULL) send_void(&state->api, menu, "release");
}

static void mac_tray_show(MacId target, MacSelector command, MacId sender) {
    MacWindowState *state = state_for_target(target);
    (void)command;
    (void)sender;
    if (!state) return;
    int activated = 0;
    for (size_t i = 0; i < state->group->count; ++i) {
        MacWindowState *other = &state->group->windows[i];
        if (mac_window_cancelled(other) || !other->tray_hidden) continue;
        other->tray_hidden = 0;
        mac_show_window(other, !activated);
        if (!other->no_activate) activated = 1;
    }
}

static void mac_tray_exit(MacId target, MacSelector command, MacId sender) {
    MacWindowState *state = state_for_target(target);
    (void)command;
    (void)sender;
    if (state) mac_close_group(state);
}

static MacId mac_tray_menu_item(MacWindowState *state, const char *title,
                                 const char *action) {
    MacApi *api = &state->api;
    MacId item = send_id(api, (MacId)api->get_class("NSMenuItem"), "alloc");
    item = ((MacId (*)(MacId, MacSelector, MacId, MacSelector, MacId))
        api->message)(item, selector(api, "initWithTitle:action:keyEquivalent:"),
                      ns_string(api, title), selector(api, action),
                      ns_string(api, ""));
    if (item != NULL) send_void_id(api, item, "setTarget:", state->target);
    return item;
}

static int mac_tray_create(MacWindowState *state, char *error,
                            size_t error_size) {
    MacApi *api = &state->api;
    MacId bar, item, button, menu, show, exit, image;
    MacClass bar_class = api->get_class("NSStatusBar");
    if (state->tray_item != NULL) {
        if (!responds_to(api, state->tray_item, "isVisible") ||
            ((signed char (*)(MacId, MacSelector))api->message)(
                state->tray_item, selector(api, "isVisible"))) return 1;
        mac_tray_dispose(state);
    }
    if (bar_class == NULL || api->get_class("NSMenu") == NULL ||
        api->get_class("NSMenuItem") == NULL) goto unavailable;
    bar = send_id(api, (MacId)bar_class, "systemStatusBar");
    if (bar == NULL || !responds_to(api, bar, "statusItemWithLength:"))
        goto unavailable;
    item = ((MacId (*)(MacId, MacSelector, double))api->message)(
        bar, selector(api, "statusItemWithLength:"), -1.0);
    if (item == NULL) goto unavailable;
    state->tray_bar = bar;
    state->tray_item = send_id(api, item, "retain");
    button = send_id(api, item, "button");
    if (button == NULL) goto failed;
    menu = send_id_id(api, send_id(api, (MacId)api->get_class("NSMenu"),
                                   "alloc"), "initWithTitle:",
                       ns_string(api, "Application"));
    if (menu == NULL) goto failed;
    state->tray_menu = menu;
    show = mac_tray_menu_item(state, "Show", "zsharpTrayShow:");
    if (show == NULL) goto failed;
    send_void_id(api, menu, "addItem:", show);
    send_void(api, show, "release");
    exit = mac_tray_menu_item(state, "Exit", "zsharpTrayExit:");
    if (exit == NULL) goto failed;
    send_void_id(api, menu, "addItem:", exit);
    send_void(api, exit, "release");
    send_void_id(api, item, "setMenu:", menu);
    send_void_id(api, button, "setTitle:", ns_string(api, "Z#"));
    send_void_id(api, button, "setToolTip:",
                  send_id(api, state->window, "title"));
    image = send_id(api, state->application, "applicationIconImage");
    if (image != NULL) {
        MacId small = send_id(api, image, "copy");
        if (small != NULL) {
            MacSize size = {18.0, 18.0};
            send_void_size(api, small, "setSize:", size);
            send_void_id(api, button, "setImage:", small);
            send_void_id(api, button, "setTitle:", ns_string(api, ""));
            send_void(api, small, "release");
        }
    }
    if (responds_to(api, item, "setVisible:"))
        send_void_bool(api, item, "setVisible:", 1);
    if (responds_to(api, item, "isVisible") &&
        !((signed char (*)(MacId, MacSelector))api->message)(
            item, selector(api, "isVisible"))) goto failed;
    return 1;
failed:
    mac_tray_dispose(state);
unavailable:
    snprintf(error, error_size,
             "could not create an AppKit menu-bar item with Show/Exit actions; "
             "the application window remains open");
    return 0;
}

static void mac_apply_tray_request(void *data) {
    MacQuitRequest *request = data;
    MacWindowState *state = request->state;
    MacWindowGroup *group = state->group;
    if (mac_window_cancelled(state)) return;
    if (!mac_tray_create(&group->windows[0], request->error, sizeof(request->error))) return;
    for (size_t i = 0; i < group->count; ++i) {
        MacWindowState *other = &group->windows[i];
        if (mac_window_cancelled(other)) continue;
        if (send_bool(&other->api, other->window, "isVisible") ||
            send_bool(&other->api, other->window, "isMiniaturized")) {
            other->tray_hidden = 1;
            send_void_id(&other->api, other->window, "orderOut:", NULL);
        }
    }
    request->result = 1;
}

static int mac_window_request_quit(void *data, ZSharpApplicationQuitMode mode,
                                    char *error, size_t error_size) {
    MacWindowState *state = data;
    if (state == NULL || mac_window_cancelled(state)) {
        snprintf(error, error_size, "the application window is closing");
        return 0;
    }
    if (mode == ZAPPLICATION_QUIT_REGULAR) {
        mac_window_request_close(state);
        return 1;
    }
    if (mode != ZAPPLICATION_QUIT_TRAY) {
        snprintf(error, error_size, "unknown application quit mode");
        return 0;
    }
    MacQuitRequest request = {.state = state};
    mac_dispatch(state, &request, mac_apply_tray_request);
    if (!request.result) snprintf(error, error_size, "%s",
        request.error[0] ? request.error : "the window is closing");
    return request.result;
}

/* Dock and Command-Tab are application-wide on macOS. In addition to the
 * per-window menu and cycling flags, become an accessory app when no open
 * window requests a Dock entry. */
static void mac_activation_policy(MacWindowGroup *group) {
    MacWindowState *first = &group->windows[0];
    MacApi *api = &first->api;
    long policy = 1;
    for (size_t i = 0; i < group->count; ++i) {
        MacWindowState *other = &group->windows[i];
        if (!mac_window_cancelled(other) && status_property(
            design_element(&other->program->window), "showInTaskbar", 1)) {
            policy = 0;
            break;
        }
    }
    ((signed char (*)(MacId, MacSelector, long))api->message)(
        first->application, selector(api, "setActivationPolicy:"), policy);
}

static void mac_window_closed(MacId target, MacSelector command,
                              MacId notification) {
    MacWindowState *state = state_for_target(target);
    (void)command;
    (void)notification;
    if (!state || __atomic_exchange_n(&state->closing, 1, __ATOMIC_SEQ_CST)) return;
    state->ready = 0;
    if (--state->group->open_count == 0) mac_stop_loop(state->group);
    else mac_activation_policy(state->group);
}

static void mac_window_resized(MacId target, MacSelector command,
                                MacId notification) {
    MacWindowState *state = state_for_target(target);
    (void)command;
    (void)notification;
    if (!state || !state->ready || mac_window_cancelled(state) || state->positioning) return;
    if (mac_edge(state)) position_window_from_design(state);
    layout_controls(state);
}

static void mac_screen_changed(MacId target, MacSelector command,
                               MacId notification) {
    MacWindowState *state = state_for_target(target);
    (void)notification;
    if (!state || !state->ready || mac_window_cancelled(state) || state->positioning) return;
    ZSharpUIElement *design = design_element(&state->program->window);
    if (mac_edge(state) || (property(design, "monitor") &&
        command == selector(&state->api, "zsharpDisplaysChanged:"))) {
        position_window_from_design(state);
    } else {
        MacId screen = mac_screen(state, 1, NULL, NULL, NULL);
        if (screen) state->scale = mac_screen_scale(&state->api, screen);
    }
    layout_controls(state);
}

static void mac_timer_fired(MacId target, MacSelector command, MacId timer) {
    MacWindowState *state = state_for_target(target);
    (void)command;
    (void)timer;
    if (state) mac_close_group(state);
}

static void mac_draw_background(MacId view, MacSelector command,
                                MacRect dirty) {
    MacWindowState *state = state_for_view(view);
    ZSharpUIElement *design;
    ZSharpUIProperty *background;
    ZSharpPaint paint;
    MacId colors;
    MacId gradient;
    MacRect bounds;
    size_t index;
    char ignored_error[128] = {0};
    (void)command;
    if (state == NULL) return;
    design = design_element(&state->program->window);
    background = design == NULL ? NULL : property(design, "background");
    memset(&paint, 0, sizeof(paint));
    if (!zsharp_paint_parse(background == NULL ? "#FFFFFF" :
                            background->text_value, &paint,
                            ignored_error, sizeof(ignored_error))) return;
    if (paint.kind == ZSHARP_PAINT_SOLID) {
        char color_text[8];
        sprintf(color_text, "#%06X", (unsigned)paint.colors[0]);
        send_void(&state->api,
                  ns_color(&state->api, color_text, "#FFFFFF"), "setFill");
        state->api.rect_fill(dirty);
        zsharp_paint_free(&paint);
        return;
    }
    /* Keep gradient coordinates relative to the full view. AppKit clips the
     * draw to the invalidated regions in the current graphics context. */
    bounds = send_rect(&state->api, view, "bounds");
    colors = send_id(&state->api,
        (MacId)state->api.get_class("NSMutableArray"), "array");
    for (index = 0; index < paint.color_count; index++) {
        char color_text[8];
        sprintf(color_text, "#%06X", (unsigned)paint.colors[index]);
        send_void_id(&state->api, colors, "addObject:",
                     ns_color(&state->api, color_text, "#FFFFFF"));
    }
    gradient = send_id(&state->api,
        (MacId)state->api.get_class("NSGradient"), "alloc");
    gradient = send_id_id(&state->api, gradient, "initWithColors:", colors);
    if (gradient != NULL) {
        if (paint.kind == ZSHARP_PAINT_LINEAR) {
            ((void (*)(MacId, MacSelector, MacRect, double))state->api.message)(
                gradient, selector(&state->api, "drawInRect:angle:"),
                bounds, 90.0 - paint.degrees);
        } else {
            MacPoint center;
            double radians = paint.degrees * 3.14159265358979323846 / 180.0;
            center.x = sin(radians) * 0.2;
            center.y = cos(radians) * 0.2;
            ((void (*)(MacId, MacSelector, MacRect, MacPoint))
                state->api.message)(
                    gradient,
                    selector(&state->api,
                             "drawInRect:relativeCenterPosition:"),
                    bounds, center);
        }
        send_void(&state->api, gradient, "release");
    }
    zsharp_paint_free(&paint);
}

static signed char mac_view_is_flipped(MacId view, MacSelector command) {
    (void)view;
    (void)command;
    return 1;
}

static MacId make_background_view(MacWindowState *state, MacRect frame) {
    MacApi *api = &state->api;
    MacClass view_class = api->get_class("ZombieOSZSharpGradientView");
    MacId view;
    if (view_class == NULL) {
        view_class = api->allocate_class_pair(api->get_class("NSView"),
                                              "ZombieOSZSharpGradientView", 0);
        if (view_class == NULL) return NULL;
        api->add_method(view_class, selector(api, "drawRect:"),
                        (MacImp)mac_draw_background,
                        "v@:{_NSRect={_NSPoint=dd}{_NSSize=dd}}");
        api->add_method(view_class, selector(api, "isFlipped"),
                        (MacImp)mac_view_is_flipped, "c@:");
        api->register_class_pair(view_class);
    }
    view = send_id(api, (MacId)view_class, "alloc");
    view = ((MacId (*)(MacId, MacSelector, MacRect))api->message)(
        view, selector(api, "initWithFrame:"), frame);
    if (view != NULL) send_void_integer(api, view, "setAutoresizingMask:", 2);
    return view;
}

/* The topmost transparent view accepts only draggable hits. AppKit passes
 * hitTest: a point in the flipped document's coordinates, even after scroll. */
static MacId mac_drag_hit(MacId view, MacSelector command, MacPoint point) {
    MacWindowState *state = state_for_view(view);
    (void)command;
    if (!state || mac_window_cancelled(state)) return NULL;
    for (size_t i = state->control_count; i > 0; i--) {
        MacControl *control = &state->controls[i - 1];
        MacRect r = control->frame;
        if (control->hidden || point.x < r.origin.x || point.y < r.origin.y ||
            point.x >= r.origin.x + r.size.width ||
            point.y >= r.origin.y + r.size.height) continue;
        return zsharp_window_draggable(&state->program->window, control->element)
            ? view : NULL;
    }
    return NULL;
}

static void mac_drag_down(MacId view, MacSelector command, MacId event) {
    MacWindowState *state = state_for_view(view);
    (void)command;
    if (!state || mac_window_cancelled(state) || mac_edge(state)) return;
    if (send_long(&state->api, event, "clickCount") == 2) {
        int ignored;
        mac_command_ui(state, "toggleMaximize", &ignored);
    } else {
        send_void_id(&state->api, state->window, "performWindowDragWithEvent:", event);
    }
}

static int mac_attach_drag_view(MacWindowState *state) {
    MacApi *api = &state->api;
    MacClass cls = api->get_class("ZombieOSZSharpDragView");
    if (cls == NULL) {
        cls = api->allocate_class_pair(api->get_class("NSView"), "ZombieOSZSharpDragView", 0);
        if (!cls) return 0;
        api->add_method(cls, selector(api, "hitTest:"), (MacImp)mac_drag_hit, "@@:{CGPoint=dd}");
        api->add_method(cls, selector(api, "mouseDown:"), (MacImp)mac_drag_down, "v@:@");
        api->register_class_pair(cls);
    }
    MacId view = ((MacId (*)(MacId, MacSelector, MacRect))api->message)(
        send_id(api, (MacId)cls, "alloc"), selector(api, "initWithFrame:"),
        send_rect(api, state->content, "bounds"));
    if (!view) return 0;
    send_void_integer(api, view, "setAutoresizingMask:", 18);
    send_void_id(api, state->content, "addSubview:", view);
    send_void(api, view, "release");
    return 1;
}

static MacId make_target(MacWindowState *state) {
    MacApi *api = &state->api;
    MacClass target_class = api->get_class("ZombieOSZSharpWindowTarget");
    if (target_class == NULL) {
        target_class = api->allocate_class_pair(api->get_class("NSObject"),
                                                "ZombieOSZSharpWindowTarget", 0);
        if (target_class == NULL) return NULL;
        api->add_method(target_class, selector(api, "zsharpAction:"),
                        (MacImp)mac_action, "v@:@");
        api->add_method(target_class, selector(api, "zsharpRightAction:"),
                        (MacImp)mac_right_action, "v@:@");
        api->add_method(target_class, selector(api, "windowWillClose:"),
                        (MacImp)mac_window_closed, "v@:@");
        api->add_method(target_class, selector(api, "windowDidResize:"),
                        (MacImp)mac_window_resized, "v@:@");
        api->add_method(target_class, selector(api, "windowDidChangeScreen:"),
                        (MacImp)mac_screen_changed, "v@:@");
        api->add_method(target_class, selector(api, "windowDidChangeBackingProperties:"),
                        (MacImp)mac_screen_changed, "v@:@");
        api->add_method(target_class, selector(api, "zsharpDisplaysChanged:"),
                        (MacImp)mac_screen_changed, "v@:@");
        api->add_method(target_class, selector(api, "zsharpTimer:"),
                        (MacImp)mac_timer_fired, "v@:@");
        api->add_method(target_class, selector(api, "zsharpTrayShow:"),
                        (MacImp)mac_tray_show, "v@:@");
        api->add_method(target_class, selector(api, "zsharpTrayExit:"),
                        (MacImp)mac_tray_exit, "v@:@");
        api->register_class_pair(target_class);
    }
    return send_id(api, send_id(api, (MacId)target_class, "alloc"), "init");
}

static MacControl *control_for_element(MacWindowState *state,
                                       ZSharpUIElement *element) {
    size_t index;
    for (index = 0; index < state->control_count; index++)
        if (state->controls[index].element == element)
            return &state->controls[index];
    return NULL;
}

static size_t wrapped_line_count(const char *text, size_t capacity) {
    size_t lines = 1;
    size_t column = 0;
    const unsigned char *cursor = (const unsigned char *)(text == NULL ? "" : text);
    if (capacity == 0) capacity = 1;
    while (*cursor != '\0') {
        if (*cursor == '\n') {
            lines++;
            column = 0;
            cursor++;
            continue;
        }
        if (column == capacity) {
            lines++;
            column = 0;
        }
        if ((*cursor & 0xc0u) != 0x80u) column++;
        cursor++;
    }
    return lines;
}

static int set_control_image(MacWindowState *state, MacControl *control,
                             const char *file, int keep) {
    MacApi *api = &state->api;
    char *path = file == NULL ? NULL : path_join(state->project_root, file);
    MacId image = path == NULL ? NULL : send_id_id(
        api, send_id(api, (MacId)api->get_class("NSImage"), "alloc"),
        "initWithContentsOfFile:", ns_string(api, path));
    int loaded = image != NULL;
    free(path);
    if (loaded) {
        if (keep) {
            send_void_id(api, control->widget, "setImage:", image);
            control->image_loaded = 1;
        }
        send_void(api, image, "release");
    }
    return loaded;
}

static void layout_controls(MacWindowState *state) {
    MacId clip = send_id(&state->api, state->scroll_view, "contentView");
    MacRect viewport = send_rect(&state->api, clip, "bounds");
    size_t index;
    double content_bottom = 0.0;
    ZSharpWindow *window = &state->program->window;
    ZSharpLayoutRect *rects = (ZSharpLayoutRect *)calloc(window->element_count, sizeof(*rects));
    double responsive_scale = state->layout_width > 0.0
        ? viewport.size.width / state->layout_width : 1.0;
    double origin_x;
    double origin_y;
    if (rects == NULL) return;
    if (state->layout_height > 0.0) {
        double height_scale = viewport.size.height / state->layout_height;
        if (height_scale < responsive_scale) responsive_scale = height_scale;
    }
    if (responsive_scale < 0.05) responsive_scale = 0.05;
    origin_x = (viewport.size.width - state->layout_width * responsive_scale) /
               2.0;
    origin_y = (viewport.size.height - state->layout_height * responsive_scale) /
               2.0;
    for (index = 0; index < state->control_count; index++) {
        MacControl *control = &state->controls[index];
        ZSharpUIElement *element = control->element;
        MacRect frame;
        double fallback_width = element->type == ZUI_TEXT ? 400.0 : 200.0;
        double fallback_height = element->type == ZUI_TEXT ? 48.0 : 32.0;
        double base_width = points(property(element, "width"), state->scale,
                                   fallback_width);
        double base_height = points(property(element, "height"), state->scale,
                                    fallback_height);
        ZSharpUIProperty *anchor_x = property(element, "anchorX");
        ZSharpUIProperty *anchor_y = property(element, "anchorY");
        double offset_x;
        double offset_y;
        frame.size.width = base_width * responsive_scale;
        frame.size.height = base_height * responsive_scale;
        if (element->type != ZUI_TEXT) {
            if (frame.size.width < 32.0) frame.size.width = 32.0;
            if (frame.size.height < 16.0) frame.size.height = 16.0;
        } else {
            if (frame.size.width < 24.0) frame.size.width = 24.0;
            if (property(element, "height") == NULL) {
                ZSharpUIProperty *content = property(element, "content");
                double font_size = text_size(element->variant);
                size_t capacity = (size_t)(frame.size.width /
                                                (font_size * 0.55));
                size_t lines = wrapped_line_count(
                    content == NULL ? "" : content->text_value, capacity);
                frame.size.height = (font_size * 1.3) * (double)lines + 6.0;
                if (frame.size.height < base_height * responsive_scale)
                    frame.size.height = base_height * responsive_scale;
            }
        }
        frame.origin.x = origin_x + (state->layout_width / 2.0 +
            points(property(element, "locationX"), state->scale, 0.0) -
            base_width / 2.0) * responsive_scale;
        frame.origin.y = origin_y + (state->layout_height / 2.0 -
            points(property(element, "locationY"), state->scale, 0.0) -
            base_height / 2.0) * responsive_scale;
        offset_x = points(property(element, "locationX"), state->scale, 0.0) *
                   responsive_scale;
        offset_y = points(property(element, "locationY"), state->scale, 0.0) *
                   responsive_scale;
        if (anchor_x != NULL && strcmp(anchor_x->text_value, "left") == 0)
            frame.origin.x = offset_x;
        else if (anchor_x != NULL &&
                 strcmp(anchor_x->text_value, "right") == 0)
            frame.origin.x = viewport.size.width - frame.size.width - offset_x;
        if (anchor_y != NULL && strcmp(anchor_y->text_value, "top") == 0)
            frame.origin.y = offset_y;
        else if (anchor_y != NULL &&
                 strcmp(anchor_y->text_value, "bottom") == 0)
            frame.origin.y = viewport.size.height - frame.size.height - offset_y;
        rects[element - window->elements].x = frame.origin.x;
        rects[element - window->elements].y = frame.origin.y;
        rects[element - window->elements].width = frame.size.width;
        rects[element - window->elements].height = frame.size.height;
    }
    zsharp_window_layout(window, viewport.size.width, viewport.size.height, 1.0/state->scale, rects);
    for (index = 0; index < state->control_count; index++) {
        MacControl *control = &state->controls[index];
        ZSharpUIElement *element = control->element;
        ZSharpLayoutRect *r = &rects[element - window->elements];
        ZSharpUIProperty *opacity_property = property(element, "opacity");
        double opacity = opacity_property == NULL ? 1.0 :
            strtod(opacity_property->text_value, NULL);
        MacRect frame;
        frame.origin.x = r->x; frame.origin.y = r->y;
        frame.size.width = r->width; frame.size.height = r->height;
        if (element->type == ZUI_IMAGE) {
            if (r->hidden && control->image_loaded) {
                send_void_id(&state->api, control->widget, "setImage:", NULL);
                control->image_loaded = 0;
            } else if (!r->hidden && !control->image_loaded) {
                ZSharpUIProperty *file = property(element, "file");
                (void)set_control_image(state, control,
                    file == NULL ? NULL : file->text_value, 1);
            }
        }
        if (!control->laid_out || control->hidden != r->hidden)
            send_void_bool(&state->api, control->widget, "setHidden:", r->hidden);
        if (!control->laid_out || control->opacity != opacity)
            ((void (*)(MacId, MacSelector, double))state->api.message)(
                control->widget, selector(&state->api, "setAlphaValue:"), opacity);
        if (!control->laid_out ||
            control->frame.origin.x != frame.origin.x ||
            control->frame.origin.y != frame.origin.y ||
            control->frame.size.width != frame.size.width ||
            control->frame.size.height != frame.size.height)
            send_void_rect(&state->api, control->widget, "setFrame:", frame);
        control->laid_out = 1;
        control->hidden = r->hidden;
        control->opacity = opacity;
        control->frame = frame;
        if (!r->hidden && frame.origin.y + frame.size.height > content_bottom)
            content_bottom = frame.origin.y + frame.size.height;
    }
    free(rects);
    {
        MacSize document_size;
        document_size.width = viewport.size.width;
        document_size.height = content_bottom > viewport.size.height
            ? content_bottom + 16.0 : viewport.size.height;
        if (state->document_size.width != document_size.width ||
            state->document_size.height != document_size.height) {
            state->document_size = document_size;
            send_void_size(&state->api, state->content, "setFrameSize:",
                           document_size);
        }
    }
}

static void position_window_from_design(MacWindowState *state) {
    if (state->positioning) return;
    ZSharpUIElement *design = design_element(&state->program->window);
    MacApi *api = &state->api;
    MacId screen = mac_screen(state, 0, NULL, NULL, NULL);
    if (!screen) return;
    state->positioning = 1;
    state->scale = mac_screen_scale(api, screen);
    const char *edge = mac_edge(state);
    MacRect visible = send_rect(api, screen, "visibleFrame");
    MacRect frame = send_rect(api, state->window, "frame");
    if (edge) {
        int horizontal = !strcmp(edge, "top") || !strcmp(edge, "bottom");
        /* Stretch the outer frame so native title bars are included. */
        if (horizontal && !property(design, "width") && frame.size.width != visible.size.width) {
            frame.size.width = visible.size.width;
            state->layout_width = frame.size.width;
        } else if (!horizontal && !property(design, "height") && frame.size.height != visible.size.height) {
            frame.size.height = visible.size.height;
            state->layout_height = frame.size.height;
        }
    }
    frame.origin.x = visible.origin.x + (visible.size.width - frame.size.width) / 2.0;
    frame.origin.y = visible.origin.y + (visible.size.height - frame.size.height) / 2.0;
    if (edge) {
        if (!strcmp(edge, "top")) frame.origin.y = visible.origin.y + visible.size.height - frame.size.height;
        if (!strcmp(edge, "bottom")) frame.origin.y = visible.origin.y;
        if (!strcmp(edge, "left")) frame.origin.x = visible.origin.x;
        if (!strcmp(edge, "right")) frame.origin.x = visible.origin.x + visible.size.width - frame.size.width;
    }
    frame.origin.x += points(property(design, "locationX"), state->scale, 0.0);
    frame.origin.y += points(property(design, "locationY"), state->scale, 0.0);
    ((void (*)(MacId, MacSelector, MacRect, signed char))api->message)(
        state->window, selector(api, "setFrame:display:"), frame, 1);
    state->positioning = 0;
}

static int set_window_property_ui(void *data, const char *path,
                                  ZSharpWindowValueType value_type,
                                  const char *text_value, ZSharpUIUnit unit,
                                  char *error, size_t error_size) {
    MacWindowState *state = (MacWindowState *)data;
    MacApi *api = &state->api;
    ZSharpUIElement *element = NULL;
    ZSharpUIProperty *changed = NULL;
    MacControl *control;
    if (!zsharp_window_model_set(state->program, path, value_type, text_value,
                                 unit, &element, &changed,
                                 error, error_size)) return 0;
    if (element->type == ZUI_DESIGN) {
        if (strcmp(changed->name, "title") == 0) {
            send_void_id(api, state->window, "setTitle:",
                         ns_string(api, changed->text_value));
        } else if (strcmp(changed->name, "background") == 0) {
            send_void_bool(api, state->content, "setNeedsDisplay:", 1);
        } else if (strcmp(changed->name, "scalable") == 0) {
            unsigned long style = (unsigned long)send_long(
                api, state->window, "styleMask");
            if (changed->status_value) style |= 8u;
            else style &= ~8u;
            send_void_integer(api, state->window, "setStyleMask:", style);
        } else if (strcmp(changed->name, "width") == 0 ||
                   strcmp(changed->name, "height") == 0) {
            ZSharpUIElement *design = design_element(&state->program->window);
            MacRect current = send_rect(
                api, send_id(api, state->scroll_view, "contentView"),
                "bounds");
            MacSize size;
            size.width = points(property(design, "width"), state->scale,
                                current.size.width);
            size.height = points(property(design, "height"), state->scale,
                                 current.size.height);
            send_void_size(api, state->window, "setContentSize:", size);
            layout_controls(state);
            position_window_from_design(state);
        } else if (strcmp(changed->name, "locationX") == 0 ||
                   strcmp(changed->name, "locationY") == 0) {
            position_window_from_design(state);
        } else if (strcmp(changed->name, "icon") == 0) {
            char *icon_path = path_join(state->project_root,
                                        changed->text_value);
            MacId image = icon_path == NULL ? NULL : send_id_id(
                api, send_id(api, (MacId)api->get_class("NSImage"), "alloc"),
                "initWithContentsOfFile:", ns_string(api, icon_path));
            free(icon_path);
            if (image == NULL) {
                snprintf(error, error_size, "could not load window icon '%s'",
                         changed->text_value);
                return 0;
            }
            send_void_id(api, state->application, "setApplicationIconImage:",
                         image);
            send_void(api, image, "release");
        }
    } else {
        control = control_for_element(state, element);
        if (control == NULL) {
            snprintf(error, error_size, "UI element '%s' is not active",
                     element->name);
            return 0;
        }
        if (element->type == ZUI_TEXT &&
            strcmp(changed->name, "content") == 0) {
            send_void_id(api, control->widget, "setStringValue:",
                         ns_string(api, changed->text_value));
            layout_controls(state);
        } else if (element->type == ZUI_TEXT &&
                   strcmp(changed->name, "textAlign") == 0) {
            send_void_integer(api, control->widget, "setAlignment:",
                strcmp(changed->text_value, "right") == 0 ? 2 :
                strcmp(changed->text_value, "center") == 0 ? 1 : 0);
            layout_controls(state);
        } else if (element->type == ZUI_TEXT &&
                   strcmp(changed->name, "color") == 0) {
            send_void_id(api, control->widget, "setTextColor:",
                         ns_color(api, changed->text_value, "#000000"));
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "text") == 0) {
            send_void_id(api, control->widget, "setTitle:",
                         ns_string(api, changed->text_value));
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "buttonColor") == 0) {
            send_void_id(api, control->widget, "setBezelColor:",
                         ns_color(api, changed->text_value, "#F0F0F0"));
        } else if (element->type == ZUI_BUTTON &&
                   strcmp(changed->name, "textColor") == 0) {
            send_void_id(api, control->widget, "setContentTintColor:",
                         ns_color(api, changed->text_value, "#000000"));
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "display") == 0) {
            MacId target = control->input_view == NULL
                ? control->widget : control->input_view;
            const char *setter = control->is_image_input ? "setTitle:"
                : "setPlaceholderString:";
            if (control->is_image_input || responds_to(api, target, setter))
                send_void_id(api, target, setter,
                             ns_string(api, changed->text_value));
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "contents") == 0) {
            MacId target = control->input_view == NULL
                ? control->widget : control->input_view;
            if (responds_to(api, target, "setString:"))
                send_void_id(api, target, "setString:",
                             ns_string(api, changed->text_value));
            else
                send_void_id(api, target, "setStringValue:",
                             ns_string(api, changed->text_value));
        } else if (element->type == ZUI_TEXT_INPUT &&
                   strcmp(changed->name, "focus") == 0) {
            MacId target = control->input_view == NULL
                ? control->widget : control->input_view;
            send_bool_id(api, state->window, "makeFirstResponder:",
                         changed->status_value ? target : NULL);
        } else if (element->type == ZUI_DROPDOWN &&
                   strcmp(changed->name, "selected") == 0) {
            send_void_id(api, control->widget, "selectItemWithTitle:",
                         ns_string(api, changed->text_value));
        } else if (element->type == ZUI_DROPDOWN &&
                   strcmp(changed->name, "dropdownColor") == 0) {
            send_void_id(api, control->widget, "setBezelColor:",
                         ns_color(api, changed->text_value, "#F0F0F0"));
        } else if (element->type == ZUI_DROPDOWN &&
                   strcmp(changed->name, "textColor") == 0) {
            send_void_id(api, control->widget, "setContentTintColor:",
                         ns_color(api, changed->text_value, "#000000"));
        } else if (element->type == ZUI_IMAGE &&
                   strcmp(changed->name, "file") == 0) {
            if (!set_control_image(state, control, changed->text_value,
                                   !control->hidden)) {
                snprintf(error, error_size, "could not load image '%s'",
                         changed->text_value);
                return 0;
            }
        }
        if (changed->type == ZUI_PROPERTY_MEASUREMENT ||
            strcmp(changed->name, "anchorX") == 0 ||
            strcmp(changed->name, "anchorY") == 0)
            layout_controls(state);
    }
    return 1;
}

static void apply_property_request(void *data) {
    MacPropertyRequest *request = (MacPropertyRequest *)data;
    MacWindowState *state = request->state;
    if (mac_window_cancelled(state)) {
        snprintf(request->error, sizeof(request->error),
                 "the window is closing");
        request->result = 0;
    } else {
        request->result = set_window_property_ui(
            state, request->path, request->value_type, request->text_value,
            request->unit, request->error, sizeof(request->error));
    }
}

static int get_window_property_ui(MacWindowState *state, const char *path,
                                  ZSharpWindowReadType *value_type,
                                  char **text_value, char *error,
                                  size_t error_size) {
    ZSharpUIElement *element = NULL;
    ZSharpWindowInputField field;
    MacControl *control;
    ZSharpUIProperty *contents;
    MacId input;
    MacId selection_target;
    size_t cursor_bytes;
    size_t total_characters;
    size_t total_lines;
    size_t current_line;
    size_t current_column;
    if (!zsharp_window_model_resolve_input(
            state->program, path, &element, &field, error, error_size))
        return 0;
    control = control_for_element(state, element);
    if (control == NULL) {
        snprintf(error, error_size, "textInput '%s' is not active",
                 element->name);
        return 0;
    }
    if (element->type == ZUI_DROPDOWN) {
        contents = property(element, "selected");
        if (contents == NULL || contents->text_value == NULL) {
            snprintf(error, error_size, "dropdown '%s' has no selection",
                     element->name);
            return 0;
        }
        *value_type = ZWINDOW_READ_TEXT;
        *text_value = zsharp_copy_text(contents->text_value,
                                       strlen(contents->text_value));
        if (*text_value == NULL) snprintf(error, error_size, "out of memory");
        return *text_value != NULL;
    }
    update_input(state, control);
    contents = property(element, "contents");
    if (contents == NULL || contents->text_value == NULL) {
        snprintf(error, error_size, "textInput '%s' has no contents",
                 element->name);
        return 0;
    }
    if (field == ZWINDOW_INPUT_CONTENTS) {
        *value_type = ZWINDOW_READ_TEXT;
        *text_value = zsharp_copy_text(contents->text_value,
                                       strlen(contents->text_value));
        if (*text_value == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        return 1;
    }
    input = control->input_view == NULL ? control->widget
                                        : control->input_view;
    selection_target = control->is_multiline
        ? input : send_id(&state->api, control->widget, "currentEditor");
    cursor_bytes = strlen(contents->text_value);
    if (selection_target != NULL &&
        responds_to(&state->api, selection_target, "selectedRange")) {
        MacRange selection = send_range(&state->api, selection_target,
                                        "selectedRange");
        MacId string = send_id(&state->api, input,
                               control->is_multiline ? "string"
                                                     : "stringValue");
        unsigned long length = string == NULL ? 0ul :
            (unsigned long)send_long(&state->api, string, "length");
        if (selection.location > length) selection.location = length;
        if (string != NULL) {
            MacId prefix = send_id_integer(&state->api, string,
                                            "substringToIndex:",
                                            selection.location);
            const char *prefix_text = prefix == NULL ? NULL :
                send_utf8(&state->api, prefix);
            if (prefix_text != NULL) cursor_bytes = strlen(prefix_text);
        }
    }
    zsharp_window_text_metrics(contents->text_value, cursor_bytes,
                               &total_characters, &total_lines,
                               &current_line, &current_column);
    *value_type = ZWINDOW_READ_NUMBER;
    *text_value = zsharp_window_copy_size(
        field == ZWINDOW_INPUT_TOTAL_CHARACTERS ? total_characters :
        field == ZWINDOW_INPUT_CURRENT_COLUMN ? current_column :
        field == ZWINDOW_INPUT_TOTAL_LINES ? total_lines : current_line);
    if (*text_value == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    return 1;
}

static void apply_read_request(void *data) {
    MacReadRequest *request = (MacReadRequest *)data;
    MacWindowState *state = request->state;
    if (mac_window_cancelled(state)) {
        snprintf(request->error, sizeof(request->error),
                 "the window is closing");
        request->result = 0;
    } else {
        request->result = get_window_property_ui(
            state, request->path, &request->value_type, &request->text_value,
            request->error, sizeof(request->error));
    }
}

static int runtime_set_window_property(void *data, const char *path,
                                       ZSharpWindowValueType value_type,
                                       const char *text_value,
                                       ZSharpUIUnit unit, char *error,
                                       size_t error_size) {
    MacPropertyRequest request = {
        .state = data, .path = path, .value_type = value_type, .text_value = text_value, .unit = unit
    };
    mac_dispatch(data, &request, apply_property_request);
    if (!request.result) snprintf(error, error_size, "%s",
        request.error[0] ? request.error : "the window is closing");
    return request.result;
}

static int runtime_get_window_property(void *data, const char *path,
                                       ZSharpWindowReadType *value_type,
                                       char **text_value, char *error,
                                       size_t error_size) {
    MacReadRequest request = {.state = data, .path = path};
    mac_dispatch(data, &request, apply_read_request);
    if (request.result) {
        *value_type = request.value_type;
        *text_value = request.text_value;
    } else snprintf(error, error_size, "%s",
        request.error[0] ? request.error : "the window is closing");
    return request.result;
}

static double monotonic_milliseconds(void) {
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (double)value.tv_sec * 1000.0 +
           (double)value.tv_nsec / 1000000.0;
}

static void drain_pending_requests(MacWindowState *state) {
    MacApi *api = &state->api;
    MacId run_loop = send_id(api, (MacId)api->get_class("NSRunLoop"),
                             "currentRunLoop");
    while (__atomic_load_n(&state->pending_requests, __ATOMIC_SEQ_CST) != 0) {
        MacId date = ((MacId (*)(MacId, MacSelector, double))api->message)(
            (MacId)api->get_class("NSDate"),
            selector(api, "dateWithTimeIntervalSinceNow:"), 0.001);
        send_void_id(api, run_loop, "runUntilDate:", date);
    }
}

static int wait_with_window_events(void *data, const char *milliseconds,
                                   char *error, size_t error_size) {
    MacWindowState *state = (MacWindowState *)data;
    char *end;
    double duration = strtod(milliseconds, &end);
    double deadline;
    if (end == milliseconds || *end != '\0' || !isfinite(duration) ||
        duration < 0.0 || duration > 604800000.0) {
        snprintf(error, error_size,
                 "wait/delay must be between 0ms and 604800000ms");
        return 0;
    }
    deadline = monotonic_milliseconds() + duration;
    while (monotonic_milliseconds() < deadline) {
        struct timespec pause = {0, 1000000L};
        if (mac_window_cancelled(state)) {
            snprintf(error, error_size, "the window is closing");
            return 0;
        }
        nanosleep(&pause, NULL);
    }
    return !mac_window_cancelled(state);
}

static int create_controls(MacWindowState *state, MacId content,
                           double width, double height, char *error,
                           size_t error_size) {
    ZSharpWindow *window = &state->program->window;
    MacApi *api = &state->api;
    size_t index;
    state->controls = (MacControl *)calloc(window->element_count,
                                           sizeof(*state->controls));
    if (state->controls == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (index = 0; index < window->element_count; index++) {
        ZSharpUIElement *element = &window->elements[index];
        MacControl *control;
        MacRect frame;
        double fallback_width = element->type == ZUI_TEXT ? 400.0 : 200.0;
        double fallback_height = element->type == ZUI_TEXT ? 48.0 : 32.0;
        double w, h, x, y;
        MacId widget = NULL;
        if (element->type == ZUI_DESIGN) continue;
        w = points(property(element, "width"), state->scale, fallback_width);
        h = points(property(element, "height"), state->scale, fallback_height);
        x = width / 2.0 + points(property(element, "locationX"),
                                 state->scale, 0.0) - w / 2.0;
        y = height / 2.0 + points(property(element, "locationY"),
                                  state->scale, 0.0) - h / 2.0;
        frame.origin.x = x;
        frame.origin.y = y;
        frame.size.width = w;
        frame.size.height = h;
        control = &state->controls[state->control_count];
        control->element = element;
        control->state = state;
        if (element->type == ZUI_CONTAINER) {
            ZSharpUIProperty *fill = property(element, "background");
            if (!fill) fill = property(element, "backgroundColor");
            widget = send_id(api, (MacId)api->get_class("NSView"), "new");
            if (fill) {
                MacId color = ns_color(api, fill->text_value, "#00000000");
                send_void_bool(api, widget, "setWantsLayer:", 1);
                send_void_id(api, send_id(api, widget, "layer"), "setBackgroundColor:",
                             send_id(api, color, "CGColor"));
            }
            send_void(api, widget, "autorelease");
        } else if (element->type == ZUI_TEXT) {
            ZSharpUIProperty *value = property(element, "content");
            widget = send_id_id(api, (MacId)api->get_class("NSTextField"),
                                "labelWithString:",
                                ns_string(api, value == NULL ? "" : value->text_value));
            send_void_id(api, widget, "setTextColor:", ns_color(api,
                property(element, "color") == NULL ? NULL
                    : property(element, "color")->text_value, "#000000"));
            send_void_id(api, widget, "setFont:", system_font(api,
                text_size(element->variant), element->variant != NULL &&
                (strcmp(element->variant, "title") == 0 ||
                 strcmp(element->variant, "header") == 0)));
            {
                ZSharpUIProperty *alignment = property(element, "textAlign");
                send_void_integer(api, widget, "setAlignment:",
                    alignment != NULL && alignment->text_value != NULL &&
                    strcmp(alignment->text_value, "right") == 0 ? 2 :
                    alignment != NULL && alignment->text_value != NULL &&
                    strcmp(alignment->text_value, "center") == 0 ? 1 : 0);
            }
            {
                MacId cell = send_id(api, widget, "cell");
                if (cell != NULL) {
                    send_void_bool(api, cell, "setWraps:", 1);
                    send_void_bool(api, cell, "setScrollable:", 0);
                    send_void_integer(api, cell, "setLineBreakMode:", 0);
                }
            }
        } else if (element->type == ZUI_BUTTON) {
            ZSharpUIProperty *value = property(element, "text");
            widget = ((MacId (*)(MacId, MacSelector, MacId, MacId, MacSelector))
                api->message)((MacId)api->get_class("NSButton"),
                    selector(api, "buttonWithTitle:target:action:"),
                    ns_string(api, value == NULL ? "" : value->text_value),
                    state->target, selector(api, "zsharpAction:"));
            send_void_id(api, widget, "setBezelColor:", ns_color(api,
                property(element, "buttonColor") == NULL ? NULL
                    : property(element, "buttonColor")->text_value, "#F0F0F0"));
            if (property(element, "textColor") != NULL)
                send_void_id(api, widget, "setContentTintColor:", ns_color(api,
                    property(element, "textColor")->text_value, "#000000"));
        } else if (element->type == ZUI_IMAGE) {
            widget = ((MacId (*)(MacId, MacSelector, MacRect))api->message)(
                send_id(api, (MacId)api->get_class("NSImageView"), "alloc"),
                selector(api, "initWithFrame:"), frame);
            send_void_integer(api, widget, "setImageScaling:", 3);
        } else if (element->type == ZUI_DROPDOWN) {
            ZSharpUIProperty *options = property(element, "options");
            ZSharpUIProperty *selected = property(element, "selected");
            size_t option_index;
            widget = ((MacId (*)(MacId, MacSelector, MacRect, signed char))
                api->message)(
                    send_id(api, (MacId)api->get_class("NSPopUpButton"),
                            "alloc"),
                    selector(api, "initWithFrame:pullsDown:"), frame, 0);
            for (option_index = 0; widget != NULL && options != NULL &&
                 option_index < options->item_count; option_index++)
                send_void_id(api, widget, "addItemWithTitle:",
                             ns_string(api, options->items[option_index]));
            if (widget != NULL && selected != NULL)
                send_void_id(api, widget, "selectItemWithTitle:",
                             ns_string(api, selected->text_value));
            if (widget != NULL) {
                send_void_id(api, widget, "setTarget:", state->target);
                ((void (*)(MacId, MacSelector, MacSelector))api->message)(
                    widget, selector(api, "setAction:"),
                    selector(api, "zsharpAction:"));
                if (property(element, "textColor") != NULL)
                    send_void_id(api, widget, "setContentTintColor:",
                        ns_color(api, property(element, "textColor")->text_value,
                                 "#000000"));
                if (property(element, "dropdownColor") != NULL)
                    send_void_id(api, widget, "setBezelColor:",
                        ns_color(api,
                            property(element, "dropdownColor")->text_value,
                            "#F0F0F0"));
            }
        } else {
            ZSharpUIProperty *type = property(element, "type");
            ZSharpUIProperty *display = property(element, "display");
            control->is_image_input = type != NULL &&
                strcmp(type->text_value, "image") == 0;
            control->is_multiline = !control->is_image_input &&
                status_property(element, "multiline", 0);
            if (control->is_image_input) {
                widget = ((MacId (*)(MacId, MacSelector, MacId, MacId,
                                     MacSelector))api->message)(
                    (MacId)api->get_class("NSButton"),
                    selector(api, "buttonWithTitle:target:action:"),
                    ns_string(api, display == NULL ? "Choose an image"
                                                   : display->text_value),
                    state->target, selector(api, "zsharpAction:"));
            } else if (control->is_multiline) {
                int wraps = status_property(element, "wrap", 1);
                MacId scroll = ((MacId (*)(MacId, MacSelector, MacRect))
                    api->message)(
                        send_id(api, (MacId)api->get_class("NSScrollView"),
                                "alloc"),
                        selector(api, "initWithFrame:"), frame);
                MacRect text_frame;
                MacId text_view;
                MacId text_container;
                if (scroll == NULL) {
                    widget = NULL;
                } else {
                    MacId clip = send_id(api, scroll, "contentView");
                    text_frame = send_rect(api, clip, "bounds");
                    text_view = ((MacId (*)(MacId, MacSelector, MacRect))
                        api->message)(
                            send_id(api, (MacId)api->get_class("NSTextView"),
                                    "alloc"),
                            selector(api, "initWithFrame:"), text_frame);
                    if (text_view == NULL) {
                        send_void(api, scroll, "release");
                        widget = NULL;
                    } else {
                        send_void_bool(api, scroll, "setHasVerticalScroller:",
                                       1);
                        send_void_bool(api, scroll, "setHasHorizontalScroller:",
                                       !wraps);
                        send_void_bool(api, scroll, "setAutohidesScrollers:",
                                       1);
                        send_void_integer(api, scroll, "setBorderType:", 2);
                        send_void_bool(api, text_view, "setRichText:", 0);
                        send_void_bool(api, text_view,
                                       "setVerticallyResizable:", 1);
                        send_void_bool(api, text_view,
                                       "setHorizontallyResizable:", !wraps);
                        send_void_integer(api, text_view,
                                          "setAutoresizingMask:", 2);
                        text_container = send_id(api, text_view,
                                                 "textContainer");
                        if (text_container != NULL) {
                            MacSize container_size;
                            container_size.width = wraps
                                ? text_frame.size.width : 10000000.0;
                            container_size.height = 10000000.0;
                            send_void_bool(api, text_container,
                                           "setWidthTracksTextView:", wraps);
                            send_void_size(api, text_container,
                                           "setContainerSize:",
                                           container_size);
                        }
                        if (display != NULL && responds_to(
                                api, text_view, "setPlaceholderString:"))
                            send_void_id(api, text_view,
                                         "setPlaceholderString:",
                                         ns_string(api, display->text_value));
                        send_void_id(api, scroll, "setDocumentView:",
                                     text_view);
                        control->input_view = text_view;
                        send_void(api, text_view, "release");
                        widget = scroll;
                    }
                }
            } else {
                widget = send_id_id(api, (MacId)api->get_class("NSTextField"),
                                    "textFieldWithString:", ns_string(api, ""));
                if (display != NULL)
                    send_void_id(api, widget, "setPlaceholderString:",
                                 ns_string(api, display->text_value));
            }
        }
        if (widget == NULL) {
            snprintf(error, error_size, "could not create UI element '%s'",
                     element->name);
            return 0;
        }
        control->widget = widget;
        send_void_rect(api, widget, "setFrame:", frame);
        send_void_integer(api, widget, "setAutoresizingMask:", 45);
        send_void_id(api, content, "addSubview:", widget);
        if (element->type == ZUI_IMAGE || element->type == ZUI_DROPDOWN || control->is_multiline)
            send_void(api, widget, "release");
        if (element->type == ZUI_IMAGE && property(element, "left") != NULL) {
            MacId gesture = send_id(api,
                (MacId)api->get_class("NSClickGestureRecognizer"), "alloc");
            gesture = ((MacId (*)(MacId, MacSelector, MacId, MacSelector))
                api->message)(gesture, selector(api, "initWithTarget:action:"),
                              state->target, selector(api, "zsharpAction:"));
            if (gesture != NULL) {
                send_void_id(api, widget, "addGestureRecognizer:", gesture);
                control->left_gesture = gesture;
                send_void(api, gesture, "release");
            }
        }
        if ((element->type == ZUI_BUTTON || element->type == ZUI_IMAGE) &&
            property(element, "right") != NULL) {
            MacId gesture = send_id(api,
                (MacId)api->get_class("NSClickGestureRecognizer"), "alloc");
            gesture = ((MacId (*)(MacId, MacSelector, MacId, MacSelector))
                api->message)(gesture, selector(api, "initWithTarget:action:"),
                              state->target,
                              selector(api, "zsharpRightAction:"));
            if (gesture != NULL) {
                send_void_integer(api, gesture, "setButtonMask:", 2);
                send_void_id(api, widget, "addGestureRecognizer:", gesture);
                control->right_gesture = gesture;
                send_void(api, gesture, "release");
            }
        }
        state->control_count++;
    }
    if (mac_edge(state)) return 1;
    for (index = 0; index < state->control_count; index++) {
        if (!zsharp_window_draggable(window, state->controls[index].element)) continue;
        if (!mac_attach_drag_view(state)) {
            snprintf(error, error_size, "could not create AppKit drag regions");
            return 0;
        }
        break;
    }
    return 1;
}

/* The nonactivating style prevents application activation. Suppress key
 * status too, so even an editable child cannot steal the keyboard. */
static signed char mac_panel_cannot_focus(MacId object, MacSelector command) {
    (void)object;
    (void)command;
    return 0;
}

static MacClass mac_panel_class(MacApi *api) {
    const char *name = "ZombieOSZSharpPassivePanel";
    MacClass cls = api->get_class(name);
    if (cls) return cls;
    cls = api->allocate_class_pair(api->get_class("NSPanel"), name, 0);
    if (!cls) return NULL;
    api->add_method(cls, selector(api, "canBecomeKeyWindow"), (MacImp)mac_panel_cannot_focus, "c@:");
    api->add_method(cls, selector(api, "canBecomeMainWindow"), (MacImp)mac_panel_cannot_focus, "c@:");
    api->register_class_pair(cls);
    return cls;
}

static int mac_create_window(MacWindowState *state, char *error, size_t error_size) {
    MacApi *api = &state->api;
    ZSharpProgram *program = state->program;
    ZSharpUIElement *design = design_element(&program->window);
    ZSharpUIProperty *value;
    MacId content;
    MacRect window_frame = {0};
    unsigned long style = 1u | 2u | 4u | 8u;
    MacId screen = mac_screen(state, 0, NULL, NULL, NULL);
    if (!screen) {
        snprintf(error, error_size, "AppKit found no display");
        return 0;
    }
    MacRect screen_frame = send_rect(api, screen, "visibleFrame");
    const char *edge = mac_edge(state);
    int horizontal = edge && (!strcmp(edge, "top") || !strcmp(edge, "bottom"));
    state->scale = mac_screen_scale(api, screen);
    window_frame.size.width = points(property(design, "width"), state->scale,
        horizontal ? screen_frame.size.width : screen_frame.size.width / 4.0);
    window_frame.size.height = points(property(design, "height"), state->scale,
        edge && !horizontal ? screen_frame.size.height : screen_frame.size.height / 4.0);
    state->layout_width = window_frame.size.width;
    state->layout_height = window_frame.size.height;
    if (!status_property(design, "scalable", 1)) style &= ~8u;
    value = property(design, "titleBar");
    int custom = value && value->text_value && !strcmp(value->text_value, "custom");
    if (custom) style |= 1UL << 15; /* NSWindowStyleMaskFullSizeContentView */
    state->no_activate = status_property(design, "noActivate", 0);
    if (state->no_activate) style |= 1UL << 7; /* NSWindowStyleMaskNonactivatingPanel */
    MacClass window_class = state->no_activate ? mac_panel_class(api) : api->get_class("NSWindow");
    state->window = ((MacId (*)(MacId, MacSelector, MacRect, unsigned long,
                               unsigned long, signed char))api->message)(
        send_id(api, (MacId)window_class, "alloc"),
        selector(api, "initWithContentRect:styleMask:backing:defer:"),
        window_frame, style, 2u, 0);
    if (!state->window) {
        snprintf(error, error_size, "could not create the AppKit window");
        return 0;
    }
    send_void_bool(api, state->window, "setReleasedWhenClosed:", 0);
    if (edge) send_void_bool(api, state->window, "setMovable:", 0);
    if (state->no_activate) {
        send_void_bool(api, state->window, "setBecomesKeyOnlyIfNeeded:", 1);
        send_void_bool(api, state->window, "setHidesOnDeactivate:", 0);
    }
    if (status_property(design, "alwaysOnTop", 0))
        send_void_integer(api, state->window, "setLevel:", 3); /* NSFloatingWindowLevel */
    if (state->group->count > 1 && responds_to(api, state->window, "setTabbingMode:"))
        send_void_integer(api, state->window, "setTabbingMode:", 2); /* NSWindowTabbingModeDisallowed */
    send_void_bool(api, state->window, "setExcludedFromWindowsMenu:",
                   !status_property(design, "showInTaskbar", 1));
    /* Replace only the mutually exclusive ParticipatesInCycle / IgnoresCycle bits. */
    unsigned long behavior = (unsigned long)send_long(api, state->window, "collectionBehavior");
    behavior &= ~((1UL << 5) | (1UL << 6));
    behavior |= status_property(design, "showInAltTab", 1) ? (1UL << 5) : (1UL << 6);
    send_void_integer(api, state->window, "setCollectionBehavior:", behavior);
    if (custom) {
        /* Retain the titled style for native key focus, zoom, resizing
         * and shadows while rendering the title area as Z# content. */
        send_void_integer(api, state->window, "setTitleVisibility:", 1);
        send_void_bool(api, state->window, "setTitlebarAppearsTransparent:", 1);
        send_void_bool(api, state->window, "setMovableByWindowBackground:", 0);
        for (unsigned long i = 0; i < 3; i++) {
            MacId button = ((MacId (*)(MacId, MacSelector, unsigned long))api->message)(
                state->window, selector(api, "standardWindowButton:"), i);
            send_void_bool(api, button, "setHidden:", 1);
        }
    }
    state->target = make_target(state);
    if (state->target == NULL) {
        snprintf(error, error_size, "could not create the AppKit event target");
        return 0;
    }
    value = property(design, "title");
    send_void_id(api, state->window, "setTitle:", ns_string(api,
        value == NULL ? program->window.name : value->text_value));
    send_void_id(api, state->window, "setDelegate:", state->target);
    content = send_id(api, state->window, "contentView");
    state->scroll_view = ((MacId (*)(MacId, MacSelector, MacRect))api->message)(
        send_id(api, (MacId)api->get_class("NSScrollView"), "alloc"),
        selector(api, "initWithFrame:"), send_rect(api, content, "bounds"));
    if (state->scroll_view != NULL) {
        if (custom) send_void_bool(api, state->scroll_view, "setAutomaticallyAdjustsContentInsets:", 0);
        send_void_bool(api, state->scroll_view, "setHasVerticalScroller:", 1);
        send_void_bool(api, state->scroll_view, "setHasHorizontalScroller:", 0);
        send_void_bool(api, state->scroll_view, "setAutohidesScrollers:", 1);
        send_void_integer(api, state->scroll_view, "setAutoresizingMask:", 18);
    }
    content = make_background_view(state, send_rect(api, content, "bounds"));
    state->content = content;
    if (state->scroll_view == NULL || content == NULL) {
        snprintf(error, error_size,
                 "could not create the AppKit gradient view");
        return 0;
    }
    send_void_id(api, state->scroll_view, "setDocumentView:", content);
    send_void_id(api, state->window, "setContentView:", state->scroll_view);
    if (!create_controls(state, content, window_frame.size.width,
                         window_frame.size.height, error, error_size)) {
        return 0;
    }
    state->ready = 1;
    position_window_from_design(state);
    layout_controls(state);
    return 1;
}

static void mac_set_app_icon(MacWindowState *state) {
    MacApi *api = &state->api;
    ZSharpProgram *program = state->program;
    ZSharpUIElement *design = design_element(&program->window);
    ZSharpUIProperty *value = property(design, "icon");
    {
        char *path = zsharp_app_icon_for_window(
            state->project_root, program->project_id,
            value == NULL ? NULL : value->text_value, NULL, 0);
        if (path != NULL) {
            MacId image = send_id_id(api, send_id(api,
                (MacId)api->get_class("NSImage"), "alloc"),
                "initWithContentsOfFile:", ns_string(api, path));
            if (image == NULL) {
                char *fallback = zsharp_app_icon_default_path(NULL, 0);
                if (fallback != NULL)
                    image = send_id_id(api, send_id(api,
                        (MacId)api->get_class("NSImage"), "alloc"),
                        "initWithContentsOfFile:", ns_string(api, fallback));
                free(fallback);
            }
            if (image != NULL) {
                send_void_id(api, state->application, "setApplicationIconImage:",
                             image);
                send_void(api, image, "release");
            }
            free(path);
        }
    }
}

static void mac_dispose_window(MacWindowState *state, MacId notifications) {
    MacApi *api = &state->api;
    if (state->target) send_void_id(api, notifications, "removeObserver:", state->target);
    if (state->window) {
        send_void_id(api, state->window, "setDelegate:", NULL);
        if (state->ready || !mac_window_cancelled(state)) send_void(api, state->window, "close");
        send_void(api, state->window, "release");
    }
    if (state->scroll_view) send_void(api, state->scroll_view, "release");
    if (state->content) send_void(api, state->content, "release");
    if (state->target) send_void(api, state->target, "release");
    free(state->controls);
}

int zsharp_window_run_group(ZSharpWindowEntry *entries, size_t count,
                            const char *project_root, ZSharpWindowCallback callback,
                            void *user_data, char *error, size_t error_size) {
    MacWindowGroup group = {.count = count, .open_count = count};
    MacApi loaded;
    MacApi *api = &loaded;
    MacId timer = NULL;
    int result = 0;
    if (getenv("ZSHARP_WINDOW_FORCE_FAILURE") != NULL) {
        snprintf(error, error_size, "forced window launch failure");
        return 0;
    }
    if (!entries || !count || !pthread_main_np() || active_group) {
        snprintf(error, error_size, "AppKit requires one window group on the main thread");
        return 0;
    }
    for (size_t i = 0; i < count; ++i) {
        ZSharpUIElement *design = entries[i].program ? design_element(&entries[i].program->window) : NULL;
        if (!design) {
            snprintf(error, error_size, "window bytecode has no design");
            return 0;
        }
        if (status_property(design, "reserveWorkArea", 0)) {
            snprintf(error, error_size, "reserveWorkArea is unavailable on macOS. Use edge without reservation.");
            return 0;
        }
    }
    if (!mac_api_load(api, error, error_size)) {
        mac_api_close(api);
        return 0;
    }
    group.windows = calloc(count, sizeof(*group.windows));
    if (!group.windows) {
        snprintf(error, error_size, "out of memory");
        mac_api_close(api);
        return 0;
    }
    MacId pool = send_id(api, send_id(api,
        (MacId)api->get_class("NSAutoreleasePool"), "alloc"), "init");
    MacId app = send_id(api, (MacId)api->get_class("NSApplication"), "sharedApplication");
    MacId notifications = send_id(api, (MacId)api->get_class("NSNotificationCenter"), "defaultCenter");
    for (size_t i = 0; i < count; ++i) {
        MacWindowState *state = &group.windows[i];
        state->api = loaded;
        state->group = &group;
        state->application = app;
        state->program = entries[i].program;
        state->project_root = project_root;
        state->callback = callback;
        state->callback_data = user_data;
        state->runtime.state = state;
        state->runtime.set_property = runtime_set_window_property;
        state->runtime.get_property = runtime_get_window_property;
        state->runtime.wait = wait_with_window_events;
        state->runtime.is_cancelled = mac_window_cancelled;
        state->runtime.task_finished = mac_task_finished;
        state->runtime.request_close = mac_window_request_close;
        state->runtime.request_quit = mac_window_request_quit;
        state->runtime.window_command = mac_window_command;
        entries[i].runtime = &state->runtime;
    }
    active_group = &group;
    mac_activation_policy(&group);
    for (size_t i = 0; i < count; ++i) {
        MacWindowState *state = &group.windows[i];
        if (!mac_create_window(state, error, error_size)) goto cleanup;
        ((void (*)(MacId, MacSelector, MacId, MacSelector, MacId, MacId))api->message)(
            notifications, selector(api, "addObserver:selector:name:object:"), state->target,
            selector(api, "zsharpDisplaysChanged:"),
            ns_string(api, "NSApplicationDidChangeScreenParametersNotification"), app);
    }
    MacWindowState *first = &group.windows[0];
    mac_set_app_icon(first);
    /* Show the startup window last so a secondary panel cannot take focus. */
    for (size_t i = count; i > 0; --i) mac_show_window(&group.windows[i - 1], i == 1);
    if (getenv("ZSHARP_DISABLE_PROJECT_STARTS") == NULL &&
        !callback(user_data, ZSHARP_WINDOW_PROJECT_STARTS, &first->runtime,
                  error, error_size)) goto stop;
    const char *autorun = getenv("ZSHARP_WINDOW_AUTORUN_CALLBACK");
    if (autorun && *autorun &&
        !callback(user_data, autorun, &first->runtime, error, error_size)) goto stop;
    const char *autoclose = getenv("ZSHARP_WINDOW_AUTOCLOSE_MS");
    if (autoclose != NULL) {
        double seconds = strtod(autoclose, NULL) / 1000.0;
        if (seconds > 0.0)
            timer = ((MacId (*)(MacId, MacSelector, double, MacId, MacSelector, MacId,
                        signed char))api->message)(
                (MacId)api->get_class("NSTimer"),
                selector(api, "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:"),
                seconds, first->target, selector(api, "zsharpTimer:"), NULL, 0);
    }
    if (!group.stopping) send_void(api, app, "run");
    result = 1;
stop:
    if (timer) send_void(api, timer, "invalidate");
    for (size_t i = 0; i < count; ++i)
        __atomic_store_n(&group.windows[i].closing, 1, __ATOMIC_SEQ_CST);
    for (size_t i = 0; i < count; ++i) drain_pending_requests(&group.windows[i]);
    if (!callback(user_data, ZSHARP_WINDOW_TASKS_STOP, &first->runtime,
                  result ? error : first->callback_error,
                  result ? error_size : sizeof(first->callback_error))) result = 0;
cleanup:
    active_group = NULL;
    mac_tray_dispose(&group.windows[0]);
    for (size_t i = 0; i < count; ++i) {
        mac_dispose_window(&group.windows[i], notifications);
        entries[i].runtime = NULL;
    }
    free(group.windows);
    send_void(api, pool, "drain");
    mac_api_close(api);
    return result;
}

int zsharp_window_run(ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size) {
    ZSharpWindowEntry entry = {.program = program};
    return zsharp_window_run_group(&entry, 1, project_root, callback, user_data, error, error_size);
}

int zsharp_window_show_hub(const char *headline, const char *reason,
                           char *error, size_t error_size) {
    MacApi api;
    MacId pool;
    MacId application;
    MacId alert;
    if (!mac_api_load(&api, error, error_size)) return 0;
    pool = send_id(&api, send_id(&api,
        (MacId)api.get_class("NSAutoreleasePool"), "alloc"), "init");
    application = send_id(&api, (MacId)api.get_class("NSApplication"),
                          "sharedApplication");
    send_void_bool(&api, application, "activateIgnoringOtherApps:", 1);
    alert = send_id(&api, (MacId)api.get_class("NSAlert"), "alloc");
    alert = send_id(&api, alert, "init");
    send_void_id(&api, alert, "setMessageText:", ns_string(&api,
        headline == NULL ? "Z# Hub" : headline));
    if (reason != NULL && reason[0] != '\0')
        send_void_id(&api, alert, "setInformativeText:", ns_string(&api,
                                                                    reason));
    send_long(&api, alert, "runModal");
    send_void(&api, pool, "drain");
    mac_api_close(&api);
    return 1;
}

#endif
