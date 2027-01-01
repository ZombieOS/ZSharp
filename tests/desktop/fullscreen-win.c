/* Exercise native fullscreen notifications across two processes on a
 * private desktop. Never switch desktops or send input to the user's apps. */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

static PROCESS_INFORMATION app;
static HWND panel, label;

static int owned(HWND window) {
    DWORD pid = 0;
    return window && GetWindowThreadProcessId(window, &pid) && pid == app.dwProcessId;
}

static BOOL CALLBACK find_panel(HWND window, LPARAM unused) {
    char title[64];
    (void)unused;
    if (!owned(window) || !GetWindowTextA(window, title, sizeof(title)) ||
        (strcmp(title, "Fullscreen test") && strcmp(title, "Timer test") &&
         strcmp(title, "Timer passed"))) return TRUE;
    panel = window;
    return FALSE;
}

static int wait_for(int visible, const char *expected) {
    char text[128] = "";
    for (int i = 0; i < 150 && owned(panel); ++i) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        HWND failure = FindWindowW(L"#32770", L"Z# callback error");
        if (owned(failure)) {
            HWND field = NULL;
            char detail[512];
            while ((field = FindWindowExW(failure, field, L"Static", NULL)))
                if (GetWindowTextA(field, detail, sizeof(detail)))
                    fprintf(stderr, "Z# callback error: %s\n", detail);
            PostMessageW(failure, WM_CLOSE, 0, 0);
            return 0;
        }
        if (!label) label = FindWindowExW(panel, NULL, L"Static", NULL);
        if (owned(label) && GetWindowTextA(label, text, sizeof(text)) &&
            !strcmp(text, expected) && !!IsWindowVisible(panel) == visible) return 1;
        Sleep(20);
    }
    fprintf(stderr, "Expected '%s', got '%s', visible %d\n", expected, text, IsWindowVisible(panel));
    return 0;
}

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Fullscreen test failed at %d: %s (Win32 %lu)\n", __LINE__, #condition, GetLastError()); \
    goto finish; \
} } while (0)

int main(int argc, char **argv) {
    int timer = argc == 4 && !strcmp(argv[3], "--timer");
    if (argc != 3 && !timer) {
        fputs("Usage: fullscreen-win <zsharp.exe> <Main.zsharp or .zapp> [--timer]\n", stderr);
        return 2;
    }
    int passed = 0;
    char name[80], command[32768];
    STARTUPINFOA startup = {0};
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HWND overlay = NULL;
    snprintf(name, sizeof(name), "ZSharpCoverage-%lu-%llu", GetCurrentProcessId(),
             (unsigned long long)GetTickCount64());
    HDESK desktop = CreateDesktopA(name, NULL, NULL, 0, GENERIC_ALL, NULL);
    CHECK(desktop && SetThreadDesktop(desktop));
    typedef HANDLE (WINAPI *SetDpiContext)(HANDLE);
    SetDpiContext set_dpi = (SetDpiContext)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    if (set_dpi && !set_dpi((HANDLE)(INT_PTR)-4)) set_dpi((HANDLE)(INT_PTR)-3);
    SetEnvironmentVariableA("ZSHARP_SKIP_UPDATE_CHECK", "1");
    SetEnvironmentVariableA("ZSHARP_SKIP_ASSOCIATION_INSTALL", "1");
    SetEnvironmentVariableA("ZSHARP_SKIP_DESKTOP_INTEGRATION", "1");
    SetEnvironmentVariableA("ZSHARP_HUB_CONSOLE_ONLY", "1");
    SetEnvironmentVariableA("ZSHARP_WINDOW_AUTOCLOSE_MS", "20000");
    startup.cb = sizeof(startup);
    startup.lpDesktop = name;
    int length = snprintf(command, sizeof(command), "\"%s\" run \"%s\"", argv[1], argv[2]);
    CHECK(length > 0 && length < (int)sizeof(command));
    CHECK(CreateProcessA(argv[1], command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                         NULL, NULL, &startup, &app));
    for (int i = 0; i < 250 && !panel; ++i) {
        CHECK(WaitForSingleObject(app.hProcess, 20) == WAIT_TIMEOUT);
        EnumDesktopWindows(desktop, find_panel, 0);
    }
    if (timer) {
        CHECK(panel && wait_for(1, "Timer passed"));
        CHECK(PostMessageW(panel, WM_CLOSE, 0, 0));
        CHECK(WaitForSingleObject(app.hProcess, 2000) == WAIT_OBJECT_0);
        DWORD result;
        CHECK(GetExitCodeProcess(app.hProcess, &result) && result == 0);
        passed = 1;
        puts("PASS: timer callbacks, cancellation, replacement, shared state and shutdown");
        goto finish;
    }
    CHECK(panel && wait_for(1, "Main clear 1"));
    RECT normal, wrapped;
    CHECK(GetWindowRect(label, &normal));
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    CHECK(GetMonitorInfoW(MonitorFromWindow(panel, MONITOR_DEFAULTTONEAREST), &monitor));
    RECT r = monitor.rcMonitor;
    int width = r.right - r.left, height = r.bottom - r.top;
    WNDCLASSW cls = {.lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL),
                     .lpszClassName = L"ZSharp.FullscreenTest"};
    CHECK(RegisterClassW(&cls));
    overlay = CreateWindowExW(0, cls.lpszClassName, L"Test app", WS_POPUP | WS_VISIBLE,
                             r.left, r.top, width, height, NULL, NULL, cls.hInstance, NULL);
    CHECK(overlay && wait_for(0, "Main covered 2"));
    CHECK(SetWindowPos(overlay, NULL, r.left, r.top, width, height - 40, SWP_NOZORDER));
    CHECK(wait_for(1, "Main clear 3"));
    CHECK(SetWindowPos(overlay, NULL, r.left, r.top, width, height, SWP_NOZORDER));
    CHECK(wait_for(0, "Main covered 4"));
    ShowWindow(overlay, SW_HIDE);
    CHECK(wait_for(1, "Main clear 5"));
    HWND stop = FindWindowExW(panel, NULL, L"Button", L"Stop");
    DWORD_PTR ignored;
    CHECK(owned(stop) && SendMessageTimeoutW(stop, BM_CLICK, 0, 0, SMTO_ABORTIFHUNG, 2000, &ignored));
    const char *stopped = "Watching has stopped and this longer label should wrap onto several lines";
    CHECK(wait_for(1, stopped));
    ShowWindow(overlay, SW_SHOW);
    Sleep(175);
    CHECK(wait_for(1, stopped));
    CHECK(FindWindowExW(panel, NULL, L"Button", L"Stopped") == stop);
    CHECK(GetWindowRect(label, &wrapped) && wrapped.bottom - wrapped.top > normal.bottom - normal.top);
    CHECK(owned(panel) && PostMessageW(panel, WM_CLOSE, 0, 0));
    CHECK(WaitForSingleObject(app.hProcess, 4000) == WAIT_OBJECT_0);
    DWORD code;
    CHECK(GetExitCodeProcess(app.hProcess, &code) && code == 0);
    passed = 1;
    puts("PASS: Z# fullscreen callback arguments, hidden restoration, unsubscribe and batched text reflow");
finish:
    if (overlay) DestroyWindow(overlay);
    if (app.hProcess) {
        if (owned(panel)) PostMessageW(panel, WM_CLOSE, 0, 0);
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
