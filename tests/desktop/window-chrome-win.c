/* Windows integration test for examples/custom-title-bar. The test never
 * switches the input desktop, sends global input, or addresses another app. */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PROCESS_INFORMATION app;
static HWND window;

static int owned(HWND handle) {
    DWORD pid = 0;
    return handle && GetWindowThreadProcessId(handle, &pid) && pid == app.dwProcessId;
}

static BOOL CALLBACK find_window(HWND handle, LPARAM ignored) {
    char type[64], title[64];
    (void)ignored;
    if (owned(handle) && IsWindowVisible(handle) &&
        GetClassNameA(handle, type, sizeof(type)) && !strcmp(type, "ZombieOS.ZSharp.Window.1") &&
        GetWindowTextA(handle, title, sizeof(title)) && !strcmp(title, "Z# Studio")) {
        window = handle;
        return FALSE;
    }
    return TRUE;
}

static LRESULT send_to(HWND handle, UINT message, WPARAM w, LPARAM l) {
    DWORD_PTR result = 0;
    if (!owned(handle) || !SendMessageTimeoutW(handle, message, w, l, SMTO_ABORTIFHUNG,
                                               3000, &result)) return -999;
    return (LRESULT)result;
}

static LPARAM coordinates(int x, int y) {
    POINT p = {x, y};
    ClientToScreen(window, &p);
    return MAKELPARAM(p.x, p.y);
}

static HWND child_at(int x, int y) {
    POINT p = {x, y};
    HWND child = ChildWindowFromPointEx(window, p, CWP_SKIPINVISIBLE);
    return child != window && owned(child) ? child : NULL;
}

static int hit(int x, int y, int expected) {
    LRESULT actual = send_to(window, WM_NCHITTEST, 0, coordinates(x, y));
    if (actual == expected) return 1;
    fprintf(stderr, "Hit at (%d, %d) returned %ld, expected %d\n", x, y, (long)actual, expected);
    return 0;
}

static int wait_for_state(int maximized, int minimized) {
    for (int i = 0; i < 150 && owned(window); i++) {
        if (!!IsZoomed(window) == maximized && !!IsIconic(window) == minimized &&
            send_to(window, WM_NULL, 0, 0) == 0) return 1;
        Sleep(20);
    }
    return 0;
}

static int check_status(const char *prefix) {
    HWND inspect = FindWindowExW(window, NULL, L"Button", L"Check window state");
    if (send_to(inspect, BM_CLICK, 0, 0) != 0) return 0;
    for (int i = 0; i < 100; ++i) {
        HWND label = NULL;
        while ((label = FindWindowExW(window, label, L"Static", NULL))) {
            char text[96];
            if (owned(label) && GetWindowTextA(label, text, sizeof(text)) &&
                !strncmp(text, prefix, strlen(prefix)) &&
                (strstr(text, "Focused") || strstr(text, "Unfocused"))) return 1;
        }
        Sleep(20);
    }
    return 0;
}

/* Diagnostics only. The test does not set a machine-specific memory limit. */
static void memory_sample(void) {
    PROCESS_MEMORY_COUNTERS_EX stats = {0};
    stats.cb = sizeof(stats);
    if (!GetProcessMemoryInfo(app.hProcess, (PROCESS_MEMORY_COUNTERS *)&stats, sizeof(stats))) return;
    printf("Studio sample: %.2f MiB private commit, %.2f MiB working set",
           stats.PrivateUsage / 1048576.0, stats.WorkingSetSize / 1048576.0);
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    size_t capacity = (stats.WorkingSetSize / system.dwPageSize + 1024) * sizeof(PSAPI_WORKING_SET_BLOCK);
    PSAPI_WORKING_SET_INFORMATION *ws = malloc(capacity);
    if (ws && QueryWorkingSet(app.hProcess, ws, (DWORD)capacity)) {
        size_t pages = 0;
        for (ULONG_PTR i = 0; i < ws->NumberOfEntries; i++)
            if (!ws->WorkingSetInfo[i].Shared) pages++;
        printf(", %.2f MiB private working set", pages * system.dwPageSize / 1048576.0);
    }
    free(ws);
    puts("");
}

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Window test failed at line %d: %s (Win32 %lu)\n", __LINE__, #condition, GetLastError()); \
    goto finish; \
} } while (0)

int main(int argc, char **argv) {
    if (argc != 3) {
        fputs("Usage: window-chrome-win <zsharp.exe> <examples/custom-title-bar/Main.zsharp>\n", stderr);
        return 2;
    }
    STARTUPINFOA startup = {0};
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    char name[80], command[32768];
    snprintf(name, sizeof(name), "ZSharpChromeTest-%lu-%llu", GetCurrentProcessId(),
             (unsigned long long)GetTickCount64());
    HDESK desktop = CreateDesktopA(name, NULL, NULL, 0, GENERIC_ALL, NULL);
    int passed = 0;
    CHECK(desktop && SetThreadDesktop(desktop));
    /* Run the probe in the same physical pixel space as the native window.
     * A DPI-unaware process sees e.g. 581 instead of 872 at 150% scaling. */
    typedef HANDLE (WINAPI *SetDpiContext)(HANDLE);
    SetDpiContext set_dpi = (SetDpiContext)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (set_dpi && !set_dpi((HANDLE)(INT_PTR)-4)) set_dpi((HANDLE)(INT_PTR)-3);
    SetEnvironmentVariableA("ZSHARP_SKIP_UPDATE_CHECK", "1");
    SetEnvironmentVariableA("ZSHARP_SKIP_ASSOCIATION_INSTALL", "1");
    SetEnvironmentVariableA("ZSHARP_SKIP_DESKTOP_INTEGRATION", "1");
    SetEnvironmentVariableA("ZSHARP_WINDOW_AUTOCLOSE_MS", "20000");
    startup.cb = sizeof(startup);
    startup.lpDesktop = name;
    int length = snprintf(command, sizeof(command), "\"%s\" run \"%s\"", argv[1], argv[2]);
    CHECK(length > 0 && length < (int)sizeof(command));
    CHECK(CreateProcessA(argv[1], command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                         NULL, NULL, &startup, &app));
    for (int i = 0; i < 300 && !window; ++i) {
        CHECK(WaitForSingleObject(app.hProcess, 20) == WAIT_TIMEOUT);
        EnumDesktopWindows(desktop, find_window, 0);
    }
    CHECK(window && wait_for_state(0, 0));
    RECT client, outer;
    CHECK(GetClientRect(window, &client) && GetWindowRect(window, &outer));
    CHECK(client.right == 872 && client.bottom == 624);
    CHECK(client.right == outer.right - outer.left && client.bottom == outer.bottom - outer.top);
    CHECK((GetWindowLongPtrW(window, GWL_STYLE) & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW);
    CHECK(hit(1, 1, HTTOPLEFT) && hit(1, 300, HTLEFT) && hit(400, 1, HTTOP));
    CHECK(hit(871, 623, HTBOTTOMRIGHT) && hit(871, 300, HTRIGHT) && hit(400, 623, HTBOTTOM));
    CHECK(hit(300, 20, HTCAPTION) && hit(45, 20, HTCAPTION));
    CHECK(hit(800, 20, HTMAXBUTTON) && hit(752, 20, HTCLIENT) && hit(848, 20, HTCLIENT));
    CHECK(hit(410, 360, HTCLIENT) && hit(120, 220, HTCLIENT));
    HWND max = child_at(800, 20), min = child_at(752, 20), close = child_at(848, 20);
    CHECK(max && min && close);
    CHECK(send_to(max, WM_NCHITTEST, 0, coordinates(800, 20)) == HTTRANSPARENT);
    CHECK(send_to(child_at(300, 20), WM_NCHITTEST, 0, coordinates(300, 20)) == HTTRANSPARENT);
    Sleep(350);
    memory_sample();
    CHECK(check_status("Restored"));
    CHECK(send_to(window, WM_NCLBUTTONDBLCLK, HTCAPTION, coordinates(300, 20)) == 0);
    CHECK(wait_for_state(1, 0));
    MONITORINFO monitor = {0};
    monitor.cbSize = sizeof(monitor);
    CHECK(GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor));
    CHECK(GetClientRect(window, &client));
    MapWindowPoints(window, NULL, (POINT *)&client, 2);
    CHECK(EqualRect(&client, &monitor.rcWork));
    CHECK(check_status("Maximized"));
    CHECK(send_to(window, WM_NCLBUTTONDBLCLK, HTCAPTION, coordinates(300, 20)) == 0);
    CHECK(wait_for_state(0, 0));
    /* Normal pointer-down is non-client. The real button owns capture on release. */
    CHECK(send_to(window, WM_NCLBUTTONDOWN, HTMAXBUTTON, coordinates(800, 20)) != -999);
    CHECK(send_to(max, WM_LBUTTONUP, 0, MAKELPARAM(24, 20)) != -999);
    CHECK(wait_for_state(1, 0));
    CHECK(send_to(max, BM_CLICK, 0, 0) == 0 && wait_for_state(0, 0));
    CHECK(send_to(min, BM_CLICK, 0, 0) == 0 && wait_for_state(0, 1));
    CHECK(send_to(window, WM_SYSCOMMAND, SC_RESTORE, 0) != -999 && wait_for_state(0, 0));
    CHECK(send_to(close, BM_CLICK, 0, 0) != -999);
    CHECK(WaitForSingleObject(app.hProcess, 4000) == WAIT_OBJECT_0);
    DWORD exit_code;
    CHECK(GetExitCodeProcess(app.hProcess, &exit_code) && exit_code == 0);
    passed = 1;
    puts("PASS: native caption, resize, Snap hit, work area, state queries and window controls");
finish:
    if (app.hProcess) {
        if (owned(window)) PostMessageW(window, WM_CLOSE, 0, 0);
        if (WaitForSingleObject(app.hProcess, 2000) == WAIT_TIMEOUT) TerminateProcess(app.hProcess, 1);
        CloseHandle(app.hThread);
        CloseHandle(app.hProcess);
    }
    if (desktop) {
        SetThreadDesktop(original);
        CloseDesktop(desktop);
    }
    return !passed;
}
