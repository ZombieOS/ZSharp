/* No real app windows, shell actions, UI Automation sessions or input. Popup
 * rows are built in a private HMENU and inspected instead of being shown. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <oleauto.h>
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "Desktop panel check failed at line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

static int is_cancelled(void *data) { return *(int *)data; }

#ifdef _WIN32
#define SHELL ((HWND)(UINT_PTR)1)
#define BAR ((HWND)(UINT_PTR)2)
#define AREA ((HWND)(UINT_PTR)3)
#define CHEVRON ((HWND)(UINT_PTR)4)
#define OVERFLOW ((HWND)(UINT_PTR)5)
#define APP ((HWND)(UINT_PTR)6)
#define FOCUS ((HWND)(UINT_PTR)7)
#define OWNER ((HWND)(UINT_PTR)8)
static HKL keyboards[] = {(HKL)(UINT_PTR)0x04090409, (HKL)(UINT_PTR)0xf0020409};
static HWND active = APP;
static int apartment, shells, reject_shell, overflow, classic = 1, clicks, uia_attempts;
static int track_calls, change_requests, cancel, change_identity, dismissals;
static UINT selection;
static DWORD original_pid = 123;
static WCHAR last_uri[128];
static TIMERPROC on_timer;
static LONG_PTR owner_data;

static HRESULT mock_init(DWORD mode) {
    CHECK(!apartment);
    apartment = (int)mode;
    return S_OK;
}
static BOOL launch(const SHELLEXECUTEINFOW *info) {
    CHECK(apartment == (COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    CHECK(!wcscmp(info->lpVerb, L"open") && !info->lpParameters);
    CHECK(info->fMask & SEE_MASK_NOASYNC);
    CHECK(wcslen(info->lpFile) < ARRAYSIZE(last_uri));
    memcpy(last_uri, info->lpFile, (wcslen(info->lpFile) + 1) * sizeof(WCHAR));
    shells++;
    return shells > reject_shell;
}
static HWND find_window(const WCHAR *name) {
    if (!wcscmp(name, L"Shell_TrayWnd")) return BAR;
    if (!wcscmp(name, L"NotifyIconOverflowWindow") && overflow) return OVERFLOW;
    return NULL;
}
static HWND find_child(HWND parent, HWND after, const WCHAR *name) {
    if (parent == BAR && !wcscmp(name, L"TrayNotifyWnd")) return AREA;
    if (classic && parent == AREA && !after && !wcscmp(name, L"Button")) return CHEVRON;
    return NULL;
}
static DWORD owner(HWND window, DWORD *pid) {
    *pid = window == APP || window == FOCUS ? original_pid : 77;
    return 42;
}
static LRESULT click(HWND window, UINT msg) {
    CHECK(window == CHEVRON && msg == BM_CLICK);
    ++clicks;
    return 1;
}
static HRESULT create_uia(void) {
    CHECK(apartment == (COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE));
    ++uia_attempts;
    return E_NOINTERFACE;
}
static int layout_list(int capacity, HKL *list) {
    if (capacity) { CHECK(capacity == 2); memcpy(list, keyboards, sizeof(keyboards)); }
    return 2;
}
static BOOL focus_info(DWORD thread, GUITHREADINFO *info) {
    CHECK(thread == 42 && info->cbSize == sizeof(*info));
    info->hwndFocus = FOCUS;
    return TRUE;
}
static BOOL activate(HWND window) {
    CHECK(window == APP || window == OWNER);
    active = window;
    return TRUE;
}
static UINT choose(HMENU menu, UINT flags, HWND window) {
    WCHAR first[280], second[280];
    CHECK(window == OWNER && active == OWNER);
    CHECK(flags & TPM_NONOTIFY && flags & TPM_RETURNCMD);
    CHECK(GetMenuItemCount(menu) == 4);
    CHECK(GetMenuStringW(menu, 1, first, ARRAYSIZE(first), MF_BYCOMMAND));
    CHECK(GetMenuStringW(menu, 2, second, ARRAYSIZE(second), MF_BYCOMMAND));
    CHECK(wcscmp(first, second) != 0);
    CHECK(GetMenuState(menu, 1, MF_BYCOMMAND) & MF_CHECKED);
    CHECK(!(GetMenuState(menu, 2, MF_BYCOMMAND) & MF_CHECKED));
    if (change_identity) ++original_pid;
    if (on_timer) {
        cancel = 1;
        on_timer(OWNER, WM_TIMER, 1, 0);
    }
    ++track_calls;
    return selection;
}
static BOOL change(HWND target, UINT msg, WPARAM wp, LPARAM lp) {
    CHECK(active == APP && target == FOCUS && msg == WM_INPUTLANGCHANGEREQUEST);
    CHECK(!wp && (HKL)lp == keyboards[1]);
    ++change_requests;
    return TRUE;
}
#define CoInitializeEx(unused, mode) mock_init(mode)
#define CoUninitialize() (apartment = 0)
#define CoCreateInstance(...) create_uia()
#define ShellExecuteExW(info) launch(info)
#define GetShellWindow() SHELL
#define FindWindowW(name, text) find_window(name)
#define FindWindowExW(parent, after, name, text) find_child(parent, after, name)
#define GetWindowThreadProcessId(window, pid) owner(window, pid)
#define IsWindowEnabled(window) ((window) == CHEVRON)
#define IsWindowVisible(window) ((window) != NULL)
#define SendMessageTimeoutW(window, msg, ...) click(window, msg)
#define GetForegroundWindow() active
#define GetKeyboardLayout(thread) keyboards[0]
#define GetKeyboardLayoutList(capacity, list) layout_list(capacity, list)
#define GetGUIThreadInfo(thread, info) focus_info(thread, info)
#define GetAncestor(target, kind) APP
#define GetCursorPos(point) (*(point) = (POINT){0, 0}, TRUE)
#define CreateWindowExW(...) OWNER
#define SetForegroundWindow(window) activate(window)
#define TrackPopupMenu(menu, flags, x, y, reserved, window, rect) choose(menu, flags, window)
#define IsWindow(window) ((window) == APP)
#define DestroyWindow(window) CHECK((window) == OWNER)
#define PostMessageW(window, msg, wp, lp) change(window, msg, wp, lp)
#undef GetWindowLongPtrW
#undef SetWindowLongPtrW
#define GetWindowLongPtrW(window, key) ((window) == OWNER ? owner_data : 0)
#define SetWindowLongPtrW(window, key, value) (owner_data = (value))
#define SetTimer(window, id, period, callback) (on_timer = (callback), (id))
#define KillTimer(window, id) (on_timer = NULL)
#define EndMenu() (++dismissals)
#endif

#include "../../native/src/desktop/desktop_panels.c"

#ifdef _WIN32
/* Exercise the XAML command path independently from Explorer discovery. */
static int toggles, releases;
static enum ToggleState toggle_state;
static HRESULT STDMETHODCALLTYPE toggle_action(IUIAutomationTogglePattern *self) {
    (void)self;
    ++toggles;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE toggle_query(IUIAutomationTogglePattern *self, enum ToggleState *state) {
    (void)self;
    *state = toggle_state;
    return S_OK;
}
static ULONG STDMETHODCALLTYPE toggle_release(IUIAutomationTogglePattern *self) {
    (void)self;
    ++releases;
    return 0;
}
static HRESULT STDMETHODCALLTYPE pattern(IUIAutomationElement *self, PATTERNID id, REFIID iid, void **out) {
    (void)self; (void)iid;
    static IUIAutomationTogglePatternVtbl methods = {
        .Toggle = toggle_action, .get_CurrentToggleState = toggle_query, .Release = toggle_release,
    };
    static IUIAutomationTogglePattern toggle = {&methods};
    *out = id == UIA_TogglePatternId ? &toggle : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}
static void check_xaml(void) {
    static IUIAutomationElementVtbl methods = {.GetCurrentPatternAs = pattern};
    IUIAutomationElement button = {&methods};
    toggle_state = ToggleState_Off;
    CHECK(panel_expand(&button) && toggles == 1 && releases == 1);
    toggle_state = ToggleState_On;
    CHECK(panel_expand(&button) && toggles == 1 && releases == 2);
}
#endif

int main(void) {
    char error[256];
    const char *ops[] = {"openWifi", "openBluetooth", "openTray", "openKeyboardLayout"};
    CHECK(!zsharp_desktop_open_panel(NULL, error, sizeof(error)) && *error);
    CHECK(!zsharp_desktop_open_panel("openTray:other", error, sizeof(error)) && *error);
    CHECK(!zsharp_desktop_open_panel("ms-settings:network-wifi", NULL, 0));
#ifdef _WIN32
    CHECK(_putenv_s("ZSHARP_DESKTOP_DISABLE_ACTIONS", "1") == 0);
#else
    CHECK(!setenv("ZSHARP_DESKTOP_DISABLE_ACTIONS", "1", 1));
#endif
    for (size_t i = 0; i < sizeof(ops) / sizeof(*ops); ++i) {
        CHECK(!zsharp_desktop_open_panel(ops[i], error, sizeof(error)));
        CHECK(strstr(error, "disabled"));
    }
#ifdef _WIN32
    CHECK(_putenv_s("ZSHARP_DESKTOP_DISABLE_ACTIONS", "") == 0);
#else
    CHECK(!unsetenv("ZSHARP_DESKTOP_DISABLE_ACTIONS"));
#endif
    int stopped = 1;
    CHECK(!zsharp_desktop_open_panel_ex("openWifi", is_cancelled, &stopped, error, sizeof(error)));
    CHECK(strstr(error, "cancelled"));
#ifdef _WIN32
    CHECK(!shells && !clicks && !track_calls && !apartment);
    CHECK(zsharp_desktop_open_panel("openWifi", error, sizeof(error)) && !*error);
    CHECK(shells == 1 && !wcscmp(last_uri, L"ms-availablenetworks:"));
    reject_shell = 2;
    CHECK(zsharp_desktop_open_panel("openWifi", error, sizeof(error)));
    CHECK(shells == 3 && !wcscmp(last_uri, L"ms-settings:network-wifi"));
    CHECK(zsharp_desktop_open_panel("openBluetooth", error, sizeof(error)));
    CHECK(!wcscmp(last_uri, L"ms-settings:bluetooth"));
    reject_shell = 5;
    CHECK(!zsharp_desktop_open_panel("openBluetooth", error, sizeof(error)) && *error);
    CHECK(zsharp_desktop_open_panel("openTray", error, sizeof(error)) && clicks == 1);
    overflow = 1;
    CHECK(zsharp_desktop_open_panel("openTray", error, sizeof(error)) && clicks == 1);
    overflow = classic = 0;
    CHECK(!zsharp_desktop_open_panel("openTray", error, sizeof(error)) && *error);
    CHECK(uia_attempts == 1 && clicks == 1);
    check_xaml();
    CHECK(zsharp_desktop_open_panel("openKeyboardLayout", error, sizeof(error)));
    CHECK(track_calls == 1 && !change_requests && active == APP);
    selection = 2;
    CHECK(zsharp_desktop_open_panel("openKeyboardLayout", error, sizeof(error)));
    CHECK(track_calls == 2 && change_requests == 1);
    change_identity = 1;
    CHECK(!zsharp_desktop_open_panel("openKeyboardLayout", error, sizeof(error)) && *error);
    CHECK(change_requests == 1);
    change_identity = 0;
    CHECK(zsharp_desktop_open_panel_ex("openKeyboardLayout", is_cancelled, &cancel, error, sizeof(error)));
    CHECK(dismissals == 1 && !on_timer && !owner_data && change_requests == 1);
    selection = 3;
    CHECK(zsharp_desktop_open_panel("openKeyboardLayout", error, sizeof(error)));
    CHECK(!wcscmp(last_uri, L"ms-settings:regionlanguage"));
    CHECK(!apartment && change_requests == 1 && active == APP);
    puts("PASS: desktop panel destinations, Explorer overflow, picker consent and cancellation (mock shell)");
#else
    for (size_t i = 0; i < sizeof(ops) / sizeof(*ops); ++i) {
        CHECK(!zsharp_desktop_open_panel(ops[i], error, sizeof(error)));
        CHECK(strstr(error, "require Windows"));
    }
    puts("PASS: desktop panel validation, cancellation and unsupported platforms");
#endif
    return 0;
}
