/* Fullscreen coverage for desktop windows. Included by window.c. No global
 * polling loop or worker thread. WinEvent callbacks run on the UI thread. */
#ifndef ZSHARP_WINDOW_FULLSCREEN_WIN_H
#define ZSHARP_WINDOW_FULLSCREEN_WIN_H

#include <dwmapi.h>

#define ZSHARP_FULLSCREEN_TIMER 3
#define ZSHARP_WM_FULLSCREEN_REFRESH (WM_APP + 139)

static const struct { DWORD first, last; } win_fullscreen_events[] = {
    {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
    {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
    {EVENT_OBJECT_DESTROY, EVENT_OBJECT_REORDER},
    {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
    {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}
};

/* One set of hooks for all subscribed windows on this UI thread. Keep only a
 * one-shot timer pending during a burst, including while a panel is hidden. */
typedef struct WinFullscreenWatch {
    HWINEVENTHOOK hooks[ARRAYSIZE(win_fullscreen_events)];
    WindowState *first;
    HWND pending;
    HMODULE dwm;
    typeof(&DwmGetWindowAttribute) attribute;
} WinFullscreenWatch;
static thread_local WinFullscreenWatch win_fullscreen;

static int win_full_client(const WINDOWINFO *window, const MONITORINFO *monitor) {
    const RECT *screen = &monitor->rcMonitor, *client = &window->rcClient;
    /* A normal maximized frame can extend past an unreserved screen while
     * its client fills it. F11 can retain WS_MAXIMIZE with an exact frame. */
    if ((window->dwStyle & WS_MAXIMIZE) && (window->dwStyle & WS_CAPTION) == WS_CAPTION &&
        EqualRect(screen, &monitor->rcWork) && !EqualRect(screen, &window->rcWindow))
        return 0;
    return client->left <= screen->left + 1 && client->top <= screen->top + 1 &&
           client->right >= screen->right - 1 && client->bottom >= screen->bottom - 1;
}

/* -1 means this window cannot tell us about the active application, e.g.
 * the shell or the panel itself. A visible, ordinary foreground app returns
 * 0 so a background game cannot hide the panel on the same monitor. */
static int win_fullscreen_candidate(HWND candidate, HWND panel, const MONITORINFO *monitor) {
    if (!candidate || candidate == panel || candidate == GetDesktopWindow() ||
        candidate == GetShellWindow()) return -1;
    WINDOWINFO info = {.cbSize = sizeof(info)};
    if (!GetWindowInfo(candidate, &info) || !(info.dwStyle & WS_VISIBLE) ||
        (info.dwStyle & (WS_MINIMIZE | WS_CHILD)) || (info.dwExStyle & WS_EX_NOACTIVATE))
        return -1;
    WCHAR name[64] = {0};
    GetClassNameW(candidate, name, ARRAYSIZE(name));
    if (!lstrcmpiW(name, L"WorkerW") || !lstrcmpiW(name, L"Progman") ||
        !lstrcmpiW(name, L"Shell_TrayWnd") || !lstrcmpiW(name, L"Shell_SecondaryTrayWnd") ||
        !lstrcmpiW(name, L"NotifyIconOverflowWindow")) return -1;
    DWORD cloaked = 0;
    if (win_fullscreen.attribute && SUCCEEDED(win_fullscreen.attribute(candidate,
            DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return -1;
    if (win_full_client(&info, monitor)) return 1;
    return (info.dwExStyle & WS_EX_TOOLWINDOW) ? -1 : 0;
}

static void win_fullscreen_load_dwm(void) {
    win_fullscreen.dwm = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (win_fullscreen.dwm)
        win_fullscreen.attribute = (typeof(&DwmGetWindowAttribute))
            GetProcAddress(win_fullscreen.dwm, "DwmGetWindowAttribute");
}

static void win_fullscreen_release_dwm(void) {
    if (win_fullscreen.dwm) FreeLibrary(win_fullscreen.dwm);
    win_fullscreen.dwm = NULL;
    win_fullscreen.attribute = NULL;
}

static int win_fullscreen_covered(WindowState *state) {
    HMONITOR display = IsWindowVisible(state->window) ? NULL : state->panel->last_monitor;
    if (!display) display = MonitorFromWindow(state->window, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    if (!GetMonitorInfoW(display, &monitor)) {
        /* A hidden panel's monitor may have been disconnected. */
        display = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
        if (!GetMonitorInfoW(display, &monitor)) return 0;
    }
    if (!win_fullscreen.first) win_fullscreen_load_dwm();
    HWND foreground = GetForegroundWindow();
    int result = -1;
    if (foreground && MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) == display)
        result = win_fullscreen_candidate(foreground, state->window, &monitor);
    if (result == -1) {
        /* A fullscreen client necessarily covers the center. Check just the
         * top window there when focus has moved to another display. */
        RECT r = monitor.rcMonitor;
        POINT center = {r.left + (r.right - r.left) / 2, r.top + (r.bottom - r.top) / 2};
        HWND other = GetAncestor(WindowFromPhysicalPoint(center), GA_ROOT);
        if (other != foreground)
            result = win_fullscreen_candidate(other, state->window, &monitor);
    }
    if (!win_fullscreen.first) win_fullscreen_release_dwm();
    return result == 1;
}

static int win_fullscreen_schedule(void) {
    if (win_fullscreen.pending || !win_fullscreen.first) return 1;
    HWND owner = win_fullscreen.first->window;
    if (!SetTimer(owner, ZSHARP_FULLSCREEN_TIMER, 24, NULL) &&
        !PostMessageW(owner, ZSHARP_WM_FULLSCREEN_REFRESH, 0, 0)) return 0;
    win_fullscreen.pending = owner;
    return 1;
}

static void CALLBACK win_fullscreen_event(HWINEVENTHOOK hook, DWORD event, HWND window,
                                           LONG object, LONG child, DWORD thread, DWORD time) {
    (void)hook; (void)thread; (void)time;
    if (!win_fullscreen.first || win_fullscreen.pending) return;
    if (event >= EVENT_OBJECT_CREATE) {
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (event != EVENT_OBJECT_DESTROY && window && GetAncestor(window, GA_ROOT) != window)
            return;
    }
    win_fullscreen_schedule();
}

static void win_fullscreen_stop(void) {
    for (size_t i = 0; i < ARRAYSIZE(win_fullscreen.hooks); ++i) {
        if (win_fullscreen.hooks[i]) UnhookWinEvent(win_fullscreen.hooks[i]);
        win_fullscreen.hooks[i] = NULL;
    }
    win_fullscreen_release_dwm();
}

static void win_fullscreen_unwatch(WindowState *state) {
    if (!state->panel || !state->panel->watching_fullscreen) return;
    WindowState **link = &win_fullscreen.first;
    while (*link && *link != state) link = &(*link)->panel->next_fullscreen;
    if (*link) *link = state->panel->next_fullscreen;
    state->panel->next_fullscreen = NULL;
    state->panel->watching_fullscreen = 0;
    if (win_fullscreen.pending == state->window) {
        KillTimer(state->window, ZSHARP_FULLSCREEN_TIMER);
        win_fullscreen.pending = NULL;
        win_fullscreen_schedule();
    }
    if (!win_fullscreen.first) win_fullscreen_stop();
}

static int win_fullscreen_watch(WindowState *state, char *error, size_t error_size) {
    if (state->panel->watching_fullscreen) return 1;
    if (!win_fullscreen.first) {
        win_fullscreen_load_dwm();
        for (size_t i = 0; i < ARRAYSIZE(win_fullscreen_events); ++i) {
            win_fullscreen.hooks[i] = SetWinEventHook(win_fullscreen_events[i].first,
                win_fullscreen_events[i].last, NULL, win_fullscreen_event, 0, 0, WINEVENT_OUTOFCONTEXT);
            if (!win_fullscreen.hooks[i]) {
                snprintf(error, error_size, "could not subscribe to Windows fullscreen events (%lu)",
                         GetLastError());
                win_fullscreen_stop();
                return 0;
            }
        }
    }
    state->panel->last_fullscreen = -1;
    state->panel->watching_fullscreen = 1;
    state->panel->next_fullscreen = win_fullscreen.first;
    win_fullscreen.first = state;
    /* Let the VM finish registering the handler before its first invocation. */
    if (win_fullscreen_schedule()) return 1;
    win_fullscreen_unwatch(state);
    snprintf(error, error_size, "could not schedule the initial fullscreen update");
    return 0;
}

static void win_fullscreen_refresh(HWND owner) {
    if (owner != win_fullscreen.pending) return;
    KillTimer(owner, ZSHARP_FULLSCREEN_TIMER);
    win_fullscreen.pending = NULL;
    for (WindowState *s = win_fullscreen.first, *next; s; s = next) {
        next = s->panel->next_fullscreen;
        if (!s->panel->watching_fullscreen || window_is_cancelled(s)) continue;
        int covered = win_fullscreen_covered(s);
        if (covered == s->panel->last_fullscreen) continue;
        s->panel->last_fullscreen = covered;
        char error[512] = {0};
        if (!s->callback(s->callback_data,
                         covered ? ZSHARP_WINDOW_FULLSCREEN_ON : ZSHARP_WINDOW_FULLSCREEN_OFF,
                         &s->runtime, error, sizeof(error))) {
            win_fullscreen_unwatch(s);
            show_callback_error(s, *error ? error : "The fullscreen handler failed.");
        }
    }
}

static int win_fullscreen_message(WindowState *state, UINT message, WPARAM wparam) {
    if (message == ZSHARP_WM_FULLSCREEN_REFRESH ||
        (message == WM_TIMER && wparam == ZSHARP_FULLSCREEN_TIMER)) {
        win_fullscreen_refresh(state->window);
        return 1;
    }
    if (message == WM_DESTROY) win_fullscreen_unwatch(state);
    else if (state->panel && state->panel->watching_fullscreen &&
             (message == WM_DISPLAYCHANGE || message == WM_DPICHANGED ||
              message == WM_WINDOWPOSCHANGED || message == WM_SHOWWINDOW ||
              (message == ZSHARP_WM_APPBAR && wparam == ABN_FULLSCREENAPP) ||
              (message == WM_SETTINGCHANGE && wparam == SPI_SETWORKAREA)))
        win_fullscreen_schedule();
    return 0;
}
#endif
