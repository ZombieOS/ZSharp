/* Drive only this test's child process on an isolated desktop. */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

static PROCESS_INFORMATION app;
static HWND settings, toolbar, taskbar;

static int owned(HWND handle) {
    DWORD pid = 0;
    return handle && GetWindowThreadProcessId(handle, &pid) && pid == app.dwProcessId;
}

static BOOL CALLBACK locate(HWND handle, LPARAM unused) {
    char title[80] = {0};
    (void)unused;
    if (!owned(handle) || !IsWindowVisible(handle)) return TRUE;
    GetWindowTextA(handle, title, sizeof(title));
    if (!strcmp(title, "Panel Studio")) settings = handle;
    if (!strcmp(title, "Panel Studio - Taskbar")) taskbar = handle;
    if (!strcmp(title, "Panel Studio - Toolbar")) toolbar = handle;
    return TRUE;
}

static LRESULT send_to(HWND handle, UINT message, WPARAM w, LPARAM l) {
    DWORD_PTR result = 0;
    if (!owned(handle) || !SendMessageTimeoutW(handle, message, w, l, SMTO_ABORTIFHUNG,
                                               3000, &result)) return -999;
    return (LRESULT)result;
}

static int wait_label(HWND parent, const char *expected) {
    for (int i = 0; i < 120 && owned(parent); ++i) {
        HWND label = NULL;
        while ((label = FindWindowExW(parent, label, L"Static", NULL))) {
            char text[160];
            if (GetWindowTextA(label, text, sizeof(text)) && strstr(text, expected)) return 1;
        }
        Sleep(15);
    }
    fprintf(stderr, "Label not found: %s\n", expected);
    return 0;
}

static int click(HWND parent, const wchar_t *name) {
    HWND child = FindWindowExW(parent, NULL, L"Button", name);
    return send_to(child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(8, 8)) != -999 &&
           send_to(child, WM_LBUTTONUP, 0, MAKELPARAM(8, 8)) != -999;
}

static int visible(HWND window, int value) {
    for (int i = 0; i < 100; ++i) {
        if (owned(window) && !!IsWindowVisible(window) == value) return 1;
        Sleep(20);
    }
    return 0;
}

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Window test failed at line %d: %s (Win32 %lu)\n", __LINE__, #condition, GetLastError()); \
    goto finish; \
} } while (0)

int main(int argc, char **argv) {
    if (argc != 3) {
        fputs("Usage: window-group-win <zsharp.exe> <Settings.zsharp or .zapp>\n", stderr);
        return 2;
    }
    STARTUPINFOA startup = {0};
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    char name[80], command[32768];
    snprintf(name, sizeof(name), "ZSharpGroupTest-%lu-%llu", GetCurrentProcessId(),
             (unsigned long long)GetTickCount64());
    HDESK desktop = CreateDesktopA(name, NULL, NULL, 0, GENERIC_ALL, NULL);
    int passed = 0;
    CHECK(desktop && SetThreadDesktop(desktop));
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
    for (int i = 0; i < 300 && !(settings && toolbar && taskbar); ++i) {
        CHECK(WaitForSingleObject(app.hProcess, 20) == WAIT_TIMEOUT);
        EnumDesktopWindows(desktop, locate, 0);
    }
    CHECK(settings && toolbar && taskbar);
    CHECK(wait_label(settings, " DPI"));
    LONG_PTR flags = WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    CHECK((GetWindowLongPtrW(toolbar, GWL_EXSTYLE) & flags) == flags);
    CHECK((GetWindowLongPtrW(taskbar, GWL_EXSTYLE) & flags) == flags);
    CHECK(!(GetWindowLongPtrW(settings, GWL_EXSTYLE) & flags));
    CHECK(click(settings, L"Add one") && wait_label(toolbar, "Count  1"));
    CHECK(click(toolbar, L"Add one") && wait_label(taskbar, "Count  2"));
    CHECK(click(taskbar, L"Add one") && wait_label(settings, "Count  3"));
    CHECK(click(settings, L"Toggle toolbar") && visible(toolbar, 0));
    CHECK(click(settings, L"Toggle toolbar") && visible(toolbar, 1));
    CHECK(click(settings, L"Hide settings") && visible(settings, 0));
    CHECK(click(taskbar, L"Settings") && visible(settings, 1));
    CHECK(send_to(settings, WM_CLOSE, 0, 0) != -999);
    CHECK(!IsWindow(settings) && visible(taskbar, 1) && visible(toolbar, 1));
    CHECK(click(taskbar, L"Add one") && wait_label(toolbar, "Count  4"));
    CHECK(click(taskbar, L"Quit all"));
    CHECK(WaitForSingleObject(app.hProcess, 4000) == WAIT_OBJECT_0);
    DWORD exit_code;
    CHECK(GetExitCodeProcess(app.hProcess, &exit_code) && exit_code == 0);
    passed = 1;
    puts("PASS: shared window state, cross-window actions, activation styles and shutdown");
finish:
    if (app.hProcess) {
        if (owned(settings)) PostMessageW(settings, WM_CLOSE, 0, 0);
        if (owned(toolbar)) PostMessageW(toolbar, WM_CLOSE, 0, 0);
        if (owned(taskbar)) PostMessageW(taskbar, WM_CLOSE, 0, 0);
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
