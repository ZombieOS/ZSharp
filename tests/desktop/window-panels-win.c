/* Exercise real HWNDs on a private desktop. The shell reservation service
 * is simulated so the test can never move the user's windows or taskbar. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "window/window.h"

typedef struct WindowState {
    ZSharpProgram *program;
    struct ZSharpWinPanel *panel;
    HWND window;
    UINT taskbar_created;
    double scale, rendered_scale;
    size_t control_count;
    ZSharpWindowRuntime runtime;
    ZSharpWindowCallback callback;
    void *callback_data;
} WindowState;
typedef struct WindowControl { WindowState *state; } WindowControl;

static ZSharpUIElement *find_design(ZSharpWindow *window) { return window->elements; }
static ZSharpUIProperty *find_property(ZSharpUIElement *element, const char *name) {
    for (size_t i = 0; i < element->property_count; ++i)
        if (!strcmp(element->properties[i].name, name)) return &element->properties[i];
    return NULL;
}
static int status_property(ZSharpUIElement *element, const char *name, int fallback) {
    ZSharpUIProperty *p = find_property(element, name);
    return p ? p->status_value : fallback;
}
static int measurement_pixels(ZSharpUIProperty *p, double scale, int fallback) {
    (void)scale;
    return p ? atoi(p->text_value) : fallback;
}
static double display_scale(void) { return 1; }
static void layout_controls(WindowState *state) { (void)state; }

static int registered, removed, positions, clicks, deny, bad;
static RECT reserved;
static UINT_PTR fake_appbar(DWORD message, APPBARDATA *data) {
    if (!data->hWnd || data->cbSize != sizeof(*data)) bad = 1;
    switch (message) {
        case ABM_NEW:
            if (registered || !data->uCallbackMessage) bad = 1;
            registered = 1;
            break;
        case ABM_QUERYPOS:
            if (!registered || data->uEdge != ABE_BOTTOM) bad = 1;
            data->rc.bottom -= 24; /* Existing system taskbar */
            break;
        case ABM_SETPOS:
            if (deny) return 0;
            reserved = data->rc;
            ++positions;
            break;
        case ABM_REMOVE:
            if (!registered) bad = 1;
            registered = 0;
            ++removed;
            break;
    }
    return 1;
}
/* Explorer isn't running on this desktop. Record the independent taskbar
 * overrides and verify the switcher style on the real window separately. */
static int taskbar_calls, taskbar_visible;
static HWND taskbar_window;
static HRESULT STDMETHODCALLTYPE init_taskbar(ITaskbarList *self) {
    (void)self;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE add_tab(ITaskbarList *self, HWND window) {
    (void)self;
    ++taskbar_calls;
    taskbar_visible = 1;
    taskbar_window = window;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE delete_tab(ITaskbarList *self, HWND window) {
    add_tab(self, window);
    taskbar_visible = 0;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE release_taskbar(ITaskbarList *self) {
    (void)self;
    return 0;
}
static HRESULT create_taskbar(void **result) {
    static ITaskbarListVtbl methods = {
        .HrInit = init_taskbar, .AddTab = add_tab, .DeleteTab = delete_tab,
        .Release = release_taskbar
    };
    static ITaskbarList list = { &methods };
    *result = &list;
    return S_OK;
}
#define CoCreateInstance(clsid,outer,context,iid,result) create_taskbar(result)
#define SHAppBarMessage fake_appbar
#include "window/window_panels_win.h"
#undef SHAppBarMessage
#undef CoCreateInstance

static int window_is_cancelled(void *state) { (void)state; return 0; }
static void show_callback_error(WindowState *state, const char *message) {
    (void)state;
    fprintf(stderr, "Unexpected callback failure: %s\n", message);
    bad = 1;
}
#include "window/window_fullscreen_win.h"

static int changes, covered;
static int coverage_changed(void *data, const char *event, const ZSharpWindowRuntime *runtime,
                             char *error, size_t size) {
    WindowState *state = data;
    (void)error; (void)size;
    if (&state->runtime != runtime) return 0;
    if (!strcmp(event, ZSHARP_WINDOW_FULLSCREEN_ON)) covered = 1;
    else if (!strcmp(event, ZSHARP_WINDOW_FULLSCREEN_OFF)) covered = 0;
    else return 0;
    ++changes;
    return 1;
}

static LRESULT CALLBACK test_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    WindowState *state = (WindowState *)GetWindowLongPtrW(window, GWLP_USERDATA);
    LRESULT value;
    if (state && win_fullscreen_message(state, msg, wp)) return 0;
    if (state && win_panel_message(state, window, msg, wp, lp, &value)) return value;
    if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED) ++clicks;
    return DefWindowProcW(window, msg, wp, lp);
}

static void pump(void) {
    MSG msg;
    for (int i = 0; i < 100 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++i)
        DispatchMessageW(&msg);
}

static int await_change(int count, int expected) {
    for (int i = 0; i < 150 && changes < count; ++i) {
        pump();
        Sleep(5);
    }
    return !bad && changes == count && covered == expected;
}

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Panel test failed at %d: %s (%lu)\n", __LINE__, #condition, GetLastError()); \
    goto finish; \
} } while (0)

int main(void) {
    ZSharpUIProperty properties[] = {
        {.name = "edge", .text_value = "bottom"},
        {.name = "reserveWorkArea", .status_value = 1},
        {.name = "alwaysOnTop", .status_value = 1},
        {.name = "noActivate", .status_value = 1},
        {.name = "showInAltTab", .status_value = 0},
        {.name = "showInTaskbar", .status_value = 0},
        {.name = "monitor", .text_value = "9999"},
        {.name = "locationY", .text_value = "0"},
    };
    ZSharpUIElement design = {.properties = properties, .property_count = ARRAYSIZE(properties)};
    ZSharpProgram program = {.window = {.elements = &design, .element_count = 1}};
    WindowState state = {.program = &program, .callback = coverage_changed, .callback_data = &state};
    ZSharpWinPanel second_panel = {.edge = -1};
    WindowState second = {.program = &program, .panel = &second_panel,
                          .callback = coverage_changed, .callback_data = &second};
    WindowControl control = {&state};
    RECT rect;
    LRESULT result;
    int status = 1, width, height, x, y, n;
    char error[256] = {0}, name[64];
    HWND owner = NULL, app = NULL;
    HDESK previous = GetThreadDesktop(GetCurrentThreadId());
    snprintf(name, sizeof(name), "ZSharpPanels-%lu", GetCurrentProcessId());
    HDESK desktop = CreateDesktopA(name, NULL, NULL, 0, GENERIC_ALL, NULL);
    CHECK(desktop && SetThreadDesktop(desktop));
    /* The appbar uses physical pixels even after win_panel_show restores
     * the calling thread's context. Keep the probe in those units too. */
    WinSetDpiContext set_dpi = (WinSetDpiContext)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (set_dpi && !set_dpi((HANDLE)(INT_PTR)-4)) set_dpi((HANDLE)(INT_PTR)-3);
    WNDCLASSW cls = {.lpfnWndProc = test_proc, .hInstance = GetModuleHandleW(NULL),
                     .lpszClassName = L"ZSharp.PanelTest"};
    CHECK(RegisterClassW(&cls));
    owner = CreateWindowW(cls.lpszClassName, L"Owner", WS_OVERLAPPEDWINDOW,
                          0, 0, 360, 240, NULL, NULL, cls.hInstance, NULL);
    CHECK(owner);
    ShowWindow(owner, SW_SHOW);
    SetActiveWindow(owner);
    CHECK(GetActiveWindow() == owner);
    CHECK(win_panel_init(&state, &design, &width, &height, &state.scale, error, sizeof(error)));
    CHECK(width > 0 && height > 64 && state.scale > 0);
    win_panel_origin(&state, width, 40, &x, &y);
    state.window = CreateWindowExW(win_panel_exstyle(&state), cls.lpszClassName, L"Panel",
                                    WS_POPUP, x, y, width, 40, NULL, NULL, cls.hInstance, NULL);
    CHECK(state.window);
    SetWindowLongPtrW(state.window, GWLP_USERDATA, (LONG_PTR)&state);
    CHECK(win_panel_show(&state, error, sizeof(error)));
    pump();
    CHECK(registered && !bad && positions == 1 && GetActiveWindow() == owner);
    CHECK(GetWindowRect(state.window, &rect) && EqualRect(&rect, &reserved));
    CHECK(rect.bottom == height - 24 && rect.top == height - 64);
    CHECK(win_panel_query(&state, "monitor", &n) && n == 1);
    CHECK(win_panel_query(&state, "monitorCount", &n) && n > 0);
    CHECK(win_panel_query(&state, "monitorWidth", &n) && n == width);
    CHECK(win_panel_query(&state, "monitorHeight", &n) && n == height);
    CHECK(win_panel_query(&state, "dpi", &n) && n > 0);
    CHECK(win_panel_query(&state, "workHeight", &n) && n > 0);
    CHECK(SendMessageW(state.window, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE);
    DWORD expected = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    CHECK((GetWindowLongPtrW(state.window, GWL_EXSTYLE) & expected) == expected);
    HWND button = CreateWindowW(L"BUTTON", L"Test", WS_VISIBLE | WS_CHILD,
                                 0, 0, 60, 30, state.window, NULL, cls.hInstance, NULL);
    CHECK(button);
    CHECK(win_panel_button(&control, button, WM_LBUTTONDOWN, 0, MAKELPARAM(5, 5), &result));
    CHECK(win_panel_button(&control, button, WM_LBUTTONUP, 0, MAKELPARAM(5, 5), &result));
    CHECK(clicks == 1 && GetActiveWindow() == owner);
    SendMessageW(state.window, ZSHARP_WM_APPBAR, ABN_POSCHANGED, 0);
    pump();
    CHECK(positions == 1);
    ShowWindow(state.window, SW_SHOWMINNOACTIVE);
    pump();
    CHECK(IsIconic(state.window) && !registered && removed == 1 && GetActiveWindow() == owner);
    ShowWindow(state.window, SW_SHOWNOACTIVATE);
    pump();
    CHECK(!IsIconic(state.window) && registered && positions == 2 && GetActiveWindow() == owner);
    win_panel_maximize(&state);
    pump();
    CHECK(IsZoomed(state.window) && GetActiveWindow() == owner);
    ShowWindow(state.window, SW_SHOWNOACTIVATE);
    pump();
    CHECK(!IsZoomed(state.window) && GetActiveWindow() == owner);
    CHECK(GetWindowRect(state.window, &rect) && EqualRect(&rect, &reserved));
    find_property(&design, "locationY")->text_value = "12";
    CHECK(win_panel_refresh(&state));
    CHECK(GetWindowRect(state.window, &rect) && rect.top == reserved.top &&
          rect.bottom + 12 == reserved.bottom && rect.bottom - rect.top == 40);
    MONITORINFO negative = {.cbSize = sizeof(negative), .rcMonitor = {-1920,-180,0,900},
                            .rcWork = {-1920,-146,0,852}};
    WINDOWINFO zoom = {.cbSize = sizeof(zoom), .rcClient = negative.rcWork,
                       .rcWindow = negative.rcMonitor, .dwStyle = WS_MAXIMIZE | WS_CAPTION};
    CHECK(!win_full_client(&zoom, &negative));
    zoom.rcClient = negative.rcMonitor;
    CHECK(win_full_client(&zoom, &negative));
    zoom.rcClient.top++;
    CHECK(win_full_client(&zoom, &negative));
    zoom.rcClient.right -= 2;
    CHECK(!win_full_client(&zoom, &negative));
    zoom.rcClient = negative.rcWork = negative.rcMonitor;
    zoom.rcWindow.right += 8;
    CHECK(!win_full_client(&zoom, &negative));

    /* A pending refresh must transfer to another watched window if the
     * originating subscription is removed before the timer fires. */
    second.window = owner;
    SetWindowLongPtrW(owner, GWLP_USERDATA, (LONG_PTR)&second);
    CHECK(win_fullscreen_watch(&second, error, sizeof(error)));
    CHECK(win_fullscreen_watch(&state, error, sizeof(error)));
    CHECK(win_fullscreen.pending == owner);
    win_fullscreen_unwatch(&second);
    CHECK(win_fullscreen.pending == state.window && win_fullscreen.first == &state);
    CHECK(win_fullscreen_watch(&second, error, sizeof(error)));
    CHECK(await_change(2, 0) && state.panel->last_fullscreen == 0 && second_panel.last_fullscreen == 0);
    win_fullscreen_unwatch(&second);
    win_fullscreen_unwatch(&state);
    SetWindowLongPtrW(owner, GWLP_USERDATA, 0);
    changes = 0;
    /* Simulate a borderless app changing coverage on our private desktop. */
    CHECK(win_fullscreen_watch(&state, error, sizeof(error)));
    CHECK(win_fullscreen_watch(&state, error, sizeof(error)));
    CHECK(await_change(1, 0) && !win_fullscreen_covered(&state));
    app = CreateWindowW(cls.lpszClassName, L"Foreground", WS_POPUP | WS_VISIBLE,
                        0, 0, width, height, NULL, NULL, cls.hInstance, NULL);
    CHECK(app && await_change(2, 1) && win_fullscreen_covered(&state));
    win_panel_hide_mode(&state, 1);
    CHECK(!IsWindowVisible(state.window) && registered && removed == 1);
    /* An Explorer restart drops its appbar table, including hidden bars.
     * Recover the reservation without showing or reactivating this panel. */
    state.taskbar_created = WM_APP + 211;
    registered = 0;
    SendMessageW(state.window, state.taskbar_created, 0, 0);
    pump();
    CHECK(registered && !IsWindowVisible(state.window) && state.panel->preserving);
    CHECK(win_panel_query(&state, "monitor", &n) && n == 1);
    SendMessageW(state.window, ZSHARP_WM_APPBAR, ABN_FULLSCREENAPP, TRUE);
    for (int i = 0; i < 10; ++i)
        CHECK(SetWindowPos(app, NULL, 0, 0, width - i % 2, height, SWP_NOZORDER));
    for (int i = 0; i < 12; ++i) { pump(); Sleep(5); }
    CHECK(changes == 2 && covered);
    CHECK(SetWindowPos(app, NULL, 0, 0, width, height - 40, SWP_NOZORDER));
    CHECK(await_change(3, 0) && !win_fullscreen_covered(&state));
    CHECK(win_panel_show(&state, error, sizeof(error)) && registered && removed == 1);
    CHECK(SetWindowPos(app, NULL, 0, 0, width, height, SWP_NOZORDER));
    CHECK(await_change(4, 1));
    ShowWindow(app, SW_HIDE);
    CHECK(await_change(5, 0));
    ShowWindow(app, SW_SHOW);
    CHECK(await_change(6, 1));
    ShowWindow(app, SW_SHOWMINNOACTIVE);
    CHECK(await_change(7, 0));
    ShowWindow(app, SW_RESTORE);
    CHECK(await_change(8, 1));
    CHECK(DestroyWindow(app));
    app = NULL;
    CHECK(await_change(9, 0));
    SetActiveWindow(owner);
    CHECK(GetActiveWindow() == owner);
    win_fullscreen_unwatch(&state);
    CHECK(!win_fullscreen.first && !win_fullscreen.pending && !win_fullscreen.hooks[0]);
    win_panel_hide_mode(&state, 1);
    CHECK(registered && !IsWindowVisible(state.window));
    win_panel_hide(&state);
    CHECK(!IsWindowVisible(state.window) && !registered && removed == 2);
    deny = 1;
    CHECK(!win_panel_show(&state, error, sizeof(error)) && !registered && removed == 3);
    deny = 0;
    *error = 0;
    CHECK(win_panel_show(&state, error, sizeof(error)) && registered && GetActiveWindow() == owner);
    /* Tray mode must suspend a preserved reservation. Showing a hidden
     * window from a coverage callback must not undo the user's tray choice. */
    win_panel_hide_mode(&state, 1);
    win_panel_to_tray(&state);
    CHECK(!registered && removed == 4 && !IsWindowVisible(state.window));
    CHECK(win_panel_from_tray(&state, error, sizeof(error)));
    CHECK(registered && state.panel->preserving && !IsWindowVisible(state.window));
    win_panel_to_tray(&state);
    CHECK(win_panel_show(&state, error, sizeof(error)));
    CHECK(!registered && removed == 5 && !IsWindowVisible(state.window));
    CHECK(win_panel_from_tray(&state, error, sizeof(error)));
    CHECK(registered && !state.panel->preserving && IsWindowVisible(state.window));
    CHECK(win_fullscreen_watch(&state, error, sizeof(error)));
    win_panel_hide_mode(&state, 1);
    CHECK(DestroyWindow(state.window) && !registered && removed == 6 && !bad);
    CHECK(!win_fullscreen.first && !win_fullscreen.pending && !win_fullscreen.hooks[0]);
    state.window = NULL;
    win_panel_free(&state);
    find_property(&design, "reserveWorkArea")->status_value = 0;
    for (int mask = 0; mask < 4; ++mask) {
        int taskbar = mask & 1, switcher = mask >> 1;
        find_property(&design, "showInTaskbar")->status_value = taskbar;
        find_property(&design, "showInAltTab")->status_value = switcher;
        CHECK(win_panel_init(&state, &design, &width, &height, &state.scale, error, sizeof(error)));
        state.window = CreateWindowExW(win_panel_exstyle(&state), cls.lpszClassName, L"Visibility",
                                       WS_POPUP, 0, 0, 200, 40, NULL, NULL, cls.hInstance, NULL);
        CHECK(state.window);
        SetWindowLongPtrW(state.window, GWLP_USERDATA, (LONG_PTR)&state);
        taskbar_calls = 0;
        CHECK(win_panel_show(&state, error, sizeof(error)));
        CHECK(!!(GetWindowLongPtrW(state.window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == !switcher);
        CHECK(taskbar_calls == (taskbar != switcher));
        if (taskbar_calls) CHECK(taskbar_window == state.window && taskbar_visible == taskbar);
        win_panel_hide(&state);
        if (taskbar != switcher) CHECK(taskbar_calls == 2 && !taskbar_visible);
        CHECK(DestroyWindow(state.window));
        state.window = NULL;
        win_panel_free(&state);
    }
    puts("PASS: panel focus, DPI, geometry, fullscreen transitions, tray restore, simulated appbar and all four visibility modes");
    status = 0;
finish:
    if (status && *error) fprintf(stderr, "%s\n", error);
    if (app) DestroyWindow(app);
    if (state.window) DestroyWindow(state.window);
    win_panel_free(&state);
    if (owner) DestroyWindow(owner);
    if (desktop) {
        SetThreadDesktop(previous);
        CloseDesktop(desktop);
    }
    return status;
}
