/* Windows desktop panel support. Included by window.c, on the UI thread. */
#ifndef ZSHARP_WINDOW_PANELS_WIN_H
#define ZSHARP_WINDOW_PANELS_WIN_H

#include <shobjidl.h>

#define ZSHARP_WM_APPBAR (WM_APP + 137)
#define ZSHARP_WM_REFRESH_PANEL (WM_APP + 138)

typedef HANDLE (WINAPI *WinSetDpiContext)(HANDLE);
enum WinPanelTrayMode { TRAY_NONE, TRAY_SHOW, TRAY_HIDE, TRAY_PRESERVE };
typedef struct ZSharpWinPanel {
    WinSetDpiContext set_context;
    HANDLE previous_context;
    int monitor, edge;
    int reserve, topmost, no_activate, taskbar, switcher;
    int shown, registered, positioning, pending, preserving;
    enum WinPanelTrayMode after_tray;
    HMONITOR last_monitor;
    struct WindowState *next_fullscreen;
    int watching_fullscreen, last_fullscreen;
    UINT taskbar_ready;
    RECT reservation;
    HWND pressed;
} ZSharpWinPanel;

typedef struct WinPanelMonitor {
    HMONITOR target;
    MONITORINFO info;
    int number, count;
} WinPanelMonitor;

/* The primary display is 1, followed by the other active displays in
 * enumeration order. A disconnected display falls back to the primary. */
static BOOL CALLBACK win_panel_enumerate(HMONITOR monitor, HDC dc, RECT *bounds, LPARAM data) {
    WinPanelMonitor *out = (WinPanelMonitor *)data;
    MONITORINFO info = {0};
    (void)dc;
    (void)bounds;
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        int number = (info.dwFlags & MONITORINFOF_PRIMARY) ? 1 : ++out->count;
        if (monitor == out->target || (!out->target && number == out->number)) {
            out->info = info;
            out->number = number;
        }
    }
    return TRUE;
}

static WinPanelMonitor win_panel_monitor(WindowState *state, int current) {
    WinPanelMonitor out = {0};
    out.number = state->panel->monitor;
    out.count = 1;
    if (current && state->window) {
        if (!IsWindowVisible(state->window)) out.target = state->panel->last_monitor;
        if (!out.target) out.target = MonitorFromWindow(state->window, MONITOR_DEFAULTTONEAREST);
    }
    EnumDisplayMonitors(NULL, NULL, win_panel_enumerate, (LPARAM)&out);
    if (!out.info.cbSize) {
        out.number = 1;
        out.info.cbSize = sizeof(out.info);
        GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &out.info);
    }
    return out;
}

static UINT win_panel_dpi(HWND window, const RECT *monitor) {
    typedef UINT (WINAPI *WindowDpi)(HWND);
    typedef HRESULT (WINAPI *MonitorDpi)(HMONITOR, int, UINT *, UINT *);
    if (window) {
        WindowDpi get_dpi = (WindowDpi)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
        UINT dpi = get_dpi ? get_dpi(window) : 0;
        if (dpi) return dpi;
    }
    /* Before CreateWindowEx there is no HWND to query. */
    HMODULE shcore = LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    UINT x = 0, y = 0;
    if (shcore) {
        MonitorDpi get_monitor_dpi = (MonitorDpi)GetProcAddress(shcore, "GetDpiForMonitor");
        if (get_monitor_dpi && FAILED(get_monitor_dpi(
                MonitorFromRect(monitor, MONITOR_DEFAULTTOPRIMARY), 0, &x, &y))) x = 0;
        FreeLibrary(shcore);
    }
    return x ? x : (UINT)(display_scale() * 96 + 0.5);
}

static int win_panel_query(WindowState *state, const char *op, int *out) {
    if (strncmp(op, "monitor", 7) && strncmp(op, "work", 4) && strcmp(op, "dpi")) return 0;
    WinPanelMonitor m = win_panel_monitor(state, 1);
    const RECT *screen = &m.info.rcMonitor, *work = &m.info.rcWork;
    if (!strcmp(op, "monitor")) *out = m.number;
    else if (!strcmp(op, "monitorCount")) *out = m.count;
    else if (!strcmp(op, "dpi")) *out = (int)win_panel_dpi(state->window, screen);
    else if (!strcmp(op, "monitorX")) *out = screen->left;
    else if (!strcmp(op, "monitorY")) *out = screen->top;
    else if (!strcmp(op, "monitorWidth")) *out = screen->right - screen->left;
    else if (!strcmp(op, "monitorHeight")) *out = screen->bottom - screen->top;
    else if (!strcmp(op, "workX")) *out = work->left;
    else if (!strcmp(op, "workY")) *out = work->top;
    else if (!strcmp(op, "workWidth")) *out = work->right - work->left;
    else if (!strcmp(op, "workHeight")) *out = work->bottom - work->top;
    else return 0;
    return 1;
}

static int win_panel_init(WindowState *state, ZSharpUIElement *design,
                          int *width, int *height, double *scale,
                          char *error, size_t error_size) {
    ZSharpWinPanel *p = calloc(1, sizeof(*p));
    if (!p) {
        snprintf(error, error_size, "could not allocate the window's display settings");
        return 0;
    }
    state->panel = p;
    p->no_activate = status_property(design, "noActivate", 0);
    p->topmost = status_property(design, "alwaysOnTop", 0);
    p->taskbar = status_property(design, "showInTaskbar", 1);
    p->switcher = status_property(design, "showInAltTab", 1);
    p->reserve = status_property(design, "reserveWorkArea", 0);
    p->monitor = measurement_pixels(find_property(design, "monitor"), 1.0, 1);
    p->edge = -1;
    ZSharpUIProperty *edge = find_property(design, "edge");
    if (edge && edge->text_value) {
        if (!strcmp(edge->text_value, "left")) p->edge = ABE_LEFT;
        if (!strcmp(edge->text_value, "right")) p->edge = ABE_RIGHT;
        if (!strcmp(edge->text_value, "top")) p->edge = ABE_TOP;
        if (!strcmp(edge->text_value, "bottom")) p->edge = ABE_BOTTOM;
    }
    if (p->reserve && p->edge < 0) {
        snprintf(error, error_size, "reserveWorkArea requires a screen edge");
        free(p);
        state->panel = NULL;
        return 0;
    }
    if (p->taskbar != p->switcher)
        p->taskbar_ready = RegisterWindowMessageW(L"TaskbarButtonCreated");
    /* Scope PMv2 to this window and its controls. Windows restores the
     * window's context automatically while dispatching its messages. */
    p->set_context = (WinSetDpiContext)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (p->set_context) {
        p->previous_context = p->set_context((HANDLE)(INT_PTR)-4);
        if (!p->previous_context) p->previous_context = p->set_context((HANDLE)(INT_PTR)-3);
    }
    WinPanelMonitor m = win_panel_monitor(state, 0);
    *width = m.info.rcMonitor.right - m.info.rcMonitor.left;
    *height = m.info.rcMonitor.bottom - m.info.rcMonitor.top;
    *scale = (double)win_panel_dpi(NULL, &m.info.rcMonitor) / 96.0;
    return 1;
}

static void win_panel_restore_context(ZSharpWinPanel *p) {
    if (p->previous_context) {
        p->set_context(p->previous_context);
        p->previous_context = NULL;
    }
}

static int win_panel_no_activate(WindowState *state) {
    return state->panel && state->panel->no_activate;
}

static DWORD win_panel_exstyle(WindowState *state) {
    ZSharpWinPanel *p = state->panel;
    DWORD style = WS_EX_COMPOSITED;
    if (p->no_activate) style |= WS_EX_NOACTIVATE;
    if (p->topmost) style |= WS_EX_TOPMOST;
    if (!p->switcher) style |= WS_EX_TOOLWINDOW;
    else if (p->no_activate) style |= WS_EX_APPWINDOW;
    return style;
}

/* TOOLWINDOW excludes the HWND from Alt+Tab. The two mixed modes use
 * ITaskbarList to opt the taskbar button in or out independently. */
static void win_panel_taskbar(WindowState *state, int show) {
    ZSharpWinPanel *p = state->panel;
    if (p->taskbar == p->switcher) return;
    ITaskbarList *list = NULL;
    HRESULT initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(CoCreateInstance(&CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER,
                                    &IID_ITaskbarList, (void **)&list))) {
        if (SUCCEEDED(ITaskbarList_HrInit(list))) {
            if (show && p->taskbar) ITaskbarList_AddTab(list, state->window);
            else ITaskbarList_DeleteTab(list, state->window);
        }
        ITaskbarList_Release(list);
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
}

static void win_panel_place(WindowState *state, RECT bounds, int width, int height,
                            int *x, int *y) {
    ZSharpUIElement *design = find_design(&state->program->window);
    int edge = state->panel->edge;
    *x = bounds.left + (bounds.right - bounds.left - width) / 2;
    *y = bounds.top + (bounds.bottom - bounds.top - height) / 2;
    if (edge == ABE_LEFT) *x = bounds.left;
    if (edge == ABE_RIGHT) *x = bounds.right - width;
    if (edge == ABE_TOP) *y = bounds.top;
    if (edge == ABE_BOTTOM) *y = bounds.bottom - height;
    *x += measurement_pixels(find_property(design, "locationX"), state->scale, 0);
    *y -= measurement_pixels(find_property(design, "locationY"), state->scale, 0);
}

static void win_panel_origin(WindowState *state, int width, int height, int *x, int *y) {
    WinPanelMonitor m = win_panel_monitor(state, 0);
    ZSharpWinPanel *p = state->panel;
    RECT bounds = p->edge < 0 ? m.info.rcMonitor : m.info.rcWork;
    if (p->registered && !IsRectEmpty(&p->reservation)) bounds = p->reservation;
    win_panel_place(state, bounds, width, height, x, y);
}

static APPBARDATA win_panel_data(WindowState *state) {
    APPBARDATA data = {0};
    data.cbSize = sizeof(data);
    data.hWnd = state->window;
    data.uCallbackMessage = ZSHARP_WM_APPBAR;
    data.uEdge = (UINT)state->panel->edge;
    return data;
}

static void win_panel_remove(WindowState *state) {
    ZSharpWinPanel *p = state->panel;
    if (!p->registered) return;
    p->registered = 0;
    SetRectEmpty(&p->reservation);
    APPBARDATA data = win_panel_data(state);
    SHAppBarMessage(ABM_REMOVE, &data);
}

static void win_panel_strip(RECT *rect, int edge, int thickness) {
    if (edge == ABE_LEFT) rect->right = rect->left + thickness;
    if (edge == ABE_RIGHT) rect->left = rect->right - thickness;
    if (edge == ABE_TOP) rect->bottom = rect->top + thickness;
    if (edge == ABE_BOTTOM) rect->top = rect->bottom - thickness;
}

/* Re-query the entire display, never the work rectangle already reduced by
 * this appbar. QUERYPOS can shrink the strip when another bar shares an edge. */
static int win_panel_reserve(WindowState *state, RECT screen, int thickness) {
    ZSharpWinPanel *p = state->panel;
    APPBARDATA data = win_panel_data(state);
    if (!p->registered) {
        if (!SHAppBarMessage(ABM_NEW, &data)) return 0;
        p->registered = 1;
    }
    data.rc = screen;
    win_panel_strip(&data.rc, p->edge, thickness);
    if (!SHAppBarMessage(ABM_QUERYPOS, &data)) return 0;
    win_panel_strip(&data.rc, p->edge, thickness);
    /* SETPOS broadcasts POSCHANGED to all bars, including this one. */
    if (EqualRect(&data.rc, &p->reservation)) return 1;
    if (!SHAppBarMessage(ABM_SETPOS, &data) || IsRectEmpty(&data.rc)) return 0;
    p->reservation = data.rc;
    return 1;
}

static int win_panel_refresh(WindowState *state) {
    ZSharpWinPanel *p = state->panel;
    RECT old;
    if ((!p->shown && !p->preserving) || p->positioning || p->edge < 0 || IsIconic(state->window) ||
        IsZoomed(state->window)) return 1;
    if (!GetWindowRect(state->window, &old)) return 0;
    p->positioning = 1;
    WinPanelMonitor m = win_panel_monitor(state, 0);
    RECT area = m.info.rcWork;
    ZSharpUIElement *design = find_design(&state->program->window);
    int width = old.right - old.left, height = old.bottom - old.top;
    int vertical = p->edge == ABE_LEFT || p->edge == ABE_RIGHT;
    if (p->reserve) {
        /* Reserve the gap too, so a maximized app stops at the inner edge
         * of an inset panel. Offsets are positive rightwards and upwards. */
        long long gap = measurement_pixels(find_property(design, vertical ? "locationX" : "locationY"),
                                           state->scale, 0);
        if (p->edge == ABE_RIGHT || p->edge == ABE_TOP) gap = -gap;
        long long thickness = (vertical ? width : height) + (gap > 0 ? gap : 0);
        int extent = vertical ? m.info.rcMonitor.right - m.info.rcMonitor.left
                              : m.info.rcMonitor.bottom - m.info.rcMonitor.top;
        if (thickness <= 0 || thickness >= extent ||
            !win_panel_reserve(state, m.info.rcMonitor, (int)thickness)) {
            win_panel_remove(state);
            p->positioning = 0;
            return 0;
        }
        area = p->reservation;
    }
    if (vertical && !find_property(design, "height")) height = area.bottom - area.top;
    if (!vertical && !find_property(design, "width")) width = area.right - area.left;
    int x, y;
    win_panel_place(state, area, width, height, &x, &y);
    int ok = (x == old.left && y == old.top && width == old.right - old.left &&
              height == old.bottom - old.top) ||
        SetWindowPos(state->window, NULL, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
    p->positioning = 0;
    return ok;
}

static void win_panel_defer(WindowState *state) {
    ZSharpWinPanel *p = state->panel;
    if ((p->shown || p->preserving) && !p->pending && !p->positioning && p->edge >= 0)
        p->pending = PostMessageW(state->window, ZSHARP_WM_REFRESH_PANEL, 0, 0);
}

static int win_panel_show(WindowState *state, char *error, size_t error_size) {
    ZSharpWinPanel *p = state->panel;
    HWND window = state->window;
    if (p->after_tray) {
        p->after_tray = TRAY_SHOW;
        return 1;
    }
    p->shown = 1;
    p->preserving = 0;
    if (IsIconic(window)) ShowWindow(window, p->no_activate ? SW_SHOWNOACTIVATE : SW_RESTORE);
    if (!win_panel_refresh(state)) {
        p->shown = 0;
        win_panel_remove(state);
        win_panel_restore_context(p);
        snprintf(error, error_size, "Windows could not position or reserve the requested panel");
        return 0;
    }
    if (p->no_activate || p->topmost) {
        SetWindowPos(window, p->topmost ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (!p->no_activate) ShowWindow(window, SW_SHOW);
    win_panel_taskbar(state, 1);
    win_panel_restore_context(p);
    return 1;
}

static void win_panel_maximize(WindowState *state) {
    HWND window = state->window;
    if (!win_panel_no_activate(state)) {
        ShowWindow(window, SW_MAXIMIZE);
        return;
    }
    /* SW_MAXIMIZE and WINDOWPLACEMENT.showCmd both activate even a
     * WS_EX_NOACTIVATE window. Change the zoom flag and frame together,
     * preserving the normal placement for SW_SHOWNOACTIVATE on restore. */
    if (IsIconic(window)) ShowWindow(window, SW_SHOWNOACTIVATE);
    if (IsZoomed(window)) return;
    RECT area = win_panel_monitor(state, 1).info.rcWork;
    LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    SetWindowLongPtrW(window, GWL_STYLE, style | WS_MAXIMIZE);
    if (!SetWindowPos(window, NULL, area.left, area.top, area.right - area.left,
                      area.bottom - area.top, SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED))
        SetWindowLongPtrW(window, GWL_STYLE, style);
}

static void win_panel_hide_mode(WindowState *state, int preserve) {
    ZSharpWinPanel *p = state->panel;
    if (p->after_tray) {
        p->after_tray = preserve && p->reserve && p->after_tray != TRAY_HIDE ?
            TRAY_PRESERVE : TRAY_HIDE;
        return;
    }
    if (IsWindowVisible(state->window))
        p->last_monitor = MonitorFromWindow(state->window, MONITOR_DEFAULTTONEAREST);
    p->shown = 0;
    /* Retain the existing appbar registration only when explicitly asked.
     * A subsequent ordinary hide must release it even if already hidden. */
    p->preserving = preserve && p->registered;
    if (!p->preserving) win_panel_remove(state);
    win_panel_taskbar(state, 0);
    ShowWindow(state->window, SW_HIDE);
    win_panel_restore_context(p);
}

static void win_panel_hide(WindowState *state) {
    win_panel_hide_mode(state, 0);
}

/* Tray mode releases the appbar, even if fullscreen already hid the panel.
 * Keep watching and remember the latest requested state until restored. */
static void win_panel_to_tray(WindowState *state) {
    ZSharpWinPanel *p = state->panel;
    if (p->after_tray) return;
    enum WinPanelTrayMode mode = p->preserving ? TRAY_PRESERVE :
        IsWindowVisible(state->window) ? TRAY_SHOW : TRAY_HIDE;
    if (mode != TRAY_HIDE) win_panel_hide(state);
    p->after_tray = mode;
}

static int win_panel_from_tray(WindowState *state, char *error, size_t error_size) {
    ZSharpWinPanel *p = state->panel;
    enum WinPanelTrayMode mode = p->after_tray;
    p->after_tray = TRAY_NONE;
    if (mode == TRAY_HIDE) return 1;
    if (mode != TRAY_PRESERVE) return win_panel_show(state, error, error_size);
    p->preserving = 1;
    if (win_panel_refresh(state)) return 1;
    p->preserving = 0;
    win_panel_remove(state);
    snprintf(error, error_size, "Windows could not restore the screen edge reservation");
    return 0;
}

static void win_panel_free(WindowState *state) {
    if (!state->panel) return;
    win_panel_remove(state);
    win_panel_restore_context(state->panel);
    free(state->panel);
    state->panel = NULL;
}

/* Native BUTTON handles WM_LBUTTONDOWN by calling SetFocus. Keep the click
 * and capture semantics of a normal button without activating its window. */
static int win_panel_button(WindowControl *control, HWND window, UINT message,
                            WPARAM wparam, LPARAM lparam, LRESULT *result) {
    (void)wparam;
    if (!control || !win_panel_no_activate(control->state)) return 0;
    ZSharpWinPanel *p = control->state->panel;
    *result = 0;
    if (message == WM_MOUSEACTIVATE) {
        *result = MA_NOACTIVATE;
        return 1;
    }
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
        if (!IsWindowEnabled(window)) return 1;
        SetCapture(window);
        p->pressed = window;
        SendMessageW(window, BM_SETSTATE, TRUE, 0);
        return 1;
    }
    if (p->pressed != window) return 0;
    if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE ||
        message == WM_LBUTTONUP) {
        RECT rect;
        POINT cursor = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        int click = message == WM_LBUTTONUP && IsWindowEnabled(window) &&
                    GetClientRect(window, &rect) && PtInRect(&rect, cursor);
        p->pressed = NULL;
        if (GetCapture() == window) ReleaseCapture();
        SendMessageW(window, BM_SETSTATE, FALSE, 0);
        if (click)
            SendMessageW(GetParent(window), WM_COMMAND,
                         MAKEWPARAM(GetDlgCtrlID(window), BN_CLICKED), (LPARAM)window);
        return 1;
    }
    return 0;
}

static int win_panel_message(WindowState *state, HWND window, UINT message,
                             WPARAM wparam, LPARAM lparam, LRESULT *result) {
    ZSharpWinPanel *p = state->panel;
    if (!p) return 0;
    *result = 0;
    if (message && message == state->taskbar_created) {
        /* Explorer restarted. Its appbar list and button overrides are gone. */
        p->registered = 0;
        SetRectEmpty(&p->reservation);
        win_panel_defer(state);
        if (p->shown) win_panel_taskbar(state, 1);
        return 0; /* Let the runtime restore any tray icon too. */
    }
    if (message && message == p->taskbar_ready && p->shown) {
        if (!p->taskbar) win_panel_taskbar(state, 1);
        return 0;
    }
    switch (message) {
        case WM_MOUSEACTIVATE:
            if (p->no_activate) {
                *result = MA_NOACTIVATE;
                return 1;
            }
            break;
        case WM_DESTROY:
            p->preserving = p->shown = 0;
            win_panel_remove(state);
            break;
        case WM_SHOWWINDOW:
            if (!wparam && !p->preserving) win_panel_remove(state);
            break;
        case WM_SIZE:
            if (wparam == SIZE_MINIMIZED) win_panel_remove(state);
            else if (wparam == SIZE_RESTORED) win_panel_defer(state);
            break;
        case WM_SETTINGCHANGE:
            if (wparam == SPI_SETWORKAREA) win_panel_defer(state);
            break;
        case WM_DISPLAYCHANGE:
        case WM_EXITSIZEMOVE:
            win_panel_defer(state);
            break;
        case WM_DPICHANGED: {
            const RECT *suggested = (const RECT *)lparam;
            if (!suggested || !LOWORD(wparam)) break;
            state->scale = LOWORD(wparam) / 96.0;
            state->rendered_scale = 0.0;
            if (!p->positioning)
                SetWindowPos(window, NULL, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            if (state->control_count) layout_controls(state);
            win_panel_defer(state);
            return 1;
        }
        case WM_ACTIVATE:
        case WM_WINDOWPOSCHANGED:
            if (p->registered) {
                APPBARDATA data = win_panel_data(state);
                SHAppBarMessage(message == WM_ACTIVATE ? ABM_ACTIVATE : ABM_WINDOWPOSCHANGED, &data);
            }
            break;
        case ZSHARP_WM_APPBAR:
            if (wparam == ABN_POSCHANGED) win_panel_defer(state);
            return 1;
        case ZSHARP_WM_REFRESH_PANEL:
            p->pending = 0;
            if (!win_panel_refresh(state))
                fputs("runtime warning: Windows could not refresh the screen edge reservation\n", stderr);
            return 1;
    }
    return 0;
}

#endif
