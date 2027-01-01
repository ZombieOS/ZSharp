#include "desktop_api.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int panel_error(char *error, size_t size, const char *message) {
    if (error && size) snprintf(error, size, "%s", message);
    return 0;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <uiautomation.h>

/* Only fixed OS destinations are passed here. The shell handles radio state,
 * permissions and discovery, so no network or device names enter the VM. */
static int panel_launch(const WCHAR *uri) {
    SHELLEXECUTEINFOW info = {0};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = uri;
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != 0;
}

/* Explorer's XAML taskbar can expose the chevron through different patterns.
 * Do not use translated button labels or send keystrokes to the desktop. */
static int panel_expand(IUIAutomationElement *button) {
    IUIAutomationExpandCollapsePattern *expand = NULL;
    IUIAutomationTogglePattern *toggle = NULL;
    IUIAutomationInvokePattern *invoke = NULL;
    HRESULT result = E_FAIL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(button, UIA_ExpandCollapsePatternId,
            &IID_IUIAutomationExpandCollapsePattern, (void **)&expand)) && expand) {
        result = IUIAutomationExpandCollapsePattern_Expand(expand);
        IUIAutomationExpandCollapsePattern_Release(expand);
    } else if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(button, UIA_TogglePatternId,
            &IID_IUIAutomationTogglePattern, (void **)&toggle)) && toggle) {
        enum ToggleState state;
        result = IUIAutomationTogglePattern_get_CurrentToggleState(toggle, &state);
        if (SUCCEEDED(result) && state != ToggleState_On)
            result = IUIAutomationTogglePattern_Toggle(toggle);
        IUIAutomationTogglePattern_Release(toggle);
    } else if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(button, UIA_InvokePatternId,
            &IID_IUIAutomationInvokePattern, (void **)&invoke)) && invoke) {
        result = IUIAutomationInvokePattern_Invoke(invoke);
        IUIAutomationInvokePattern_Release(invoke);
    }
    return SUCCEEDED(result);
}

/* Some XAML builds give every tray icon the same automation ID. Locate the
 * ChevronUpMed glyph in the raw tree first, then verify the nearest tray
 * button. Never invoke the first generic SystemTrayIcon in the taskbar. */
static int panel_glyph_overflow(IUIAutomation2 *uia, IUIAutomationElement *taskbar) {
    IUIAutomationCondition *raw = NULL, *glyph = NULL;
    IUIAutomationCacheRequest *cache = NULL;
    IUIAutomationTreeWalker *walker = NULL;
    IUIAutomationElement *item = NULL;
    VARIANT name = {0};
    V_VT(&name) = VT_BSTR;
    V_BSTR(&name) = SysAllocString(L"\xE971");
    int success = 0;
    if (!V_BSTR(&name) ||
        FAILED(IUIAutomation2_get_RawViewCondition(uia, &raw)) || !raw ||
        FAILED(IUIAutomation2_CreateCacheRequest(uia, &cache)) || !cache ||
        FAILED(IUIAutomationCacheRequest_put_TreeFilter(cache, raw)) ||
        FAILED(IUIAutomation2_CreatePropertyCondition(uia, UIA_NamePropertyId, name, &glyph)) || !glyph ||
        FAILED(IUIAutomationElement_FindFirstBuildCache(taskbar, TreeScope_Descendants, glyph, cache, &item)) ||
        !item || FAILED(IUIAutomation2_get_RawViewWalker(uia, &walker)) || !walker) goto done;
    for (int depth = 0; depth < 6; ++depth) {
        IUIAutomationElement *parent = NULL;
        if (FAILED(IUIAutomationTreeWalker_GetParentElement(walker, item, &parent)) || !parent) break;
        IUIAutomationElement_Release(item);
        item = parent;
        CONTROLTYPEID type = 0;
        if (FAILED(IUIAutomationElement_get_CurrentControlType(item, &type))) break;
        if (type != UIA_ButtonControlTypeId) continue;
        BSTR id = NULL;
        if (SUCCEEDED(IUIAutomationElement_get_CurrentAutomationId(item, &id)) &&
            id && !wcscmp(id, L"SystemTrayIcon")) success = panel_expand(item);
        SysFreeString(id);
        break;
    }
done:
    if (item) IUIAutomationElement_Release(item);
    if (walker) IUIAutomationTreeWalker_Release(walker);
    if (glyph) IUIAutomationCondition_Release(glyph);
    if (cache) IUIAutomationCacheRequest_Release(cache);
    if (raw) IUIAutomationCondition_Release(raw);
    SysFreeString(V_BSTR(&name));
    return success;
}

static int panel_xaml_overflow(HWND bar) {
    IUIAutomation2 *uia = NULL;
    IUIAutomationElement *taskbar = NULL, *button = NULL;
    IUIAutomationCondition *by_class = NULL, *by_id = NULL, *either = NULL;
    VARIANT name = {0};
    int success = 0;
    if (FAILED(CoCreateInstance(&CLSID_CUIAutomation8, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IUIAutomation2, (void **)&uia)) || !uia) return 0;
    V_VT(&name) = VT_BSTR;
    V_BSTR(&name) = SysAllocString(L"SystemTray.ChevronIconView");
    if (!V_BSTR(&name) ||
        FAILED(IUIAutomation2_put_ConnectionTimeout(uia, 300)) ||
        FAILED(IUIAutomation2_put_TransactionTimeout(uia, 300)) ||
        FAILED(IUIAutomation2_ElementFromHandle(uia, bar, &taskbar)) || !taskbar ||
        FAILED(IUIAutomation2_CreatePropertyCondition(uia, UIA_ClassNamePropertyId, name, &by_class)) ||
        FAILED(IUIAutomation2_CreatePropertyCondition(uia, UIA_AutomationIdPropertyId, name, &by_id)) ||
        FAILED(IUIAutomation2_CreateOrCondition(uia, by_class, by_id, &either)) ||
        FAILED(IUIAutomationElement_FindFirst(taskbar, TreeScope_Descendants, either, &button))) goto done;
    success = button ? panel_expand(button) : panel_glyph_overflow(uia, taskbar);
done:
    if (button) IUIAutomationElement_Release(button);
    if (either) IUIAutomationCondition_Release(either);
    if (by_id) IUIAutomationCondition_Release(by_id);
    if (by_class) IUIAutomationCondition_Release(by_class);
    if (taskbar) IUIAutomationElement_Release(taskbar);
    SysFreeString(V_BSTR(&name));
    IUIAutomation2_Release(uia);
    return success;
}

static DWORD panel_process(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

static int panel_overflow(int allow_uia) {
    DWORD explorer = panel_process(GetShellWindow());
    HWND bar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!explorer || panel_process(bar) != explorer) return 0;
    const WCHAR *overflow[] = { L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland" };
    for (size_t i = 0; i < ARRAYSIZE(overflow); ++i) {
        HWND open = FindWindowW(overflow[i], NULL);
        if (panel_process(open) == explorer && IsWindowVisible(open)) return 1;
    }
    HWND area = FindWindowExW(bar, NULL, L"TrayNotifyWnd", NULL);
    HWND button = area ? FindWindowExW(area, NULL, L"Button", NULL) : NULL;
    if (panel_process(button) == explorer && IsWindowVisible(button) &&
        IsWindowEnabled(button) && !FindWindowExW(area, button, L"Button", NULL)) {
        return SendMessageTimeoutW(button, BM_CLICK, 0, 0,
            SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 300, NULL) != 0;
    }
    return allow_uia && panel_xaml_overflow(bar);
}

typedef struct {
    int (*cancelled)(void *);
    void *data;
} PanelCancel;

static void CALLBACK panel_check_cancel(HWND window, UINT message, UINT_PTR id, DWORD now) {
    (void)message; (void)id; (void)now;
    PanelCancel *cancel = (PanelCancel *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (cancel && cancel->cancelled(cancel->data)) EndMenu();
}

/* Use the worker's own temporary owner. External applications never receive
 * menu command IDs. A hidden, non-activating panel may have invoked this. */
static int panel_choose(HMENU menu, HWND foreground, PanelCancel *cancel, UINT *choice) {
    POINT point;
    if (!GetCursorPos(&point) || GetForegroundWindow() != foreground) return 0;
    HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", NULL,
        WS_POPUP, point.x, point.y, 0, 0, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!owner) return 0;
    int ok = 0;
    UINT_PTR timer = 0;
    if (cancel->cancelled) {
        SetWindowLongPtrW(owner, GWLP_USERDATA, (LONG_PTR)cancel);
        if (GetWindowLongPtrW(owner, GWLP_USERDATA) != (LONG_PTR)cancel) goto done;
        timer = SetTimer(owner, 1, 100, panel_check_cancel);
        if (!timer) goto done;
    }
    if (!SetForegroundWindow(owner) && GetForegroundWindow() != owner) goto done;
    *choice = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                   point.x, point.y, 0, owner, NULL);
    ok = 1;
done:
    if (timer) KillTimer(owner, timer);
    SetWindowLongPtrW(owner, GWLP_USERDATA, 0);
    if (GetForegroundWindow() == owner && IsWindow(foreground))
        SetForegroundWindow(foreground);
    DestroyWindow(owner);
    return ok;
}

/* Input methods sharing a language have the same localized language name.
 * Include the low 32 bits of the handle to disambiguate those rows. */
static int panel_layout_row(HMENU menu, const HKL *layouts, int count, int index, HKL current) {
    WCHAR name[128], label[280];
    HKL layout = layouts[index];
    LANGID lang = LOWORD((ULONG_PTR)layout);
    int known = GetLocaleInfoW(lang, LOCALE_SLOCALIZEDDISPLAYNAME, name, ARRAYSIZE(name)) > 1;
    int duplicate = 0;
    for (int i = 0; i < count; ++i) {
        if (i != index && LOWORD((ULONG_PTR)layouts[i]) == lang) { duplicate = 1; break; }
    }
    const WCHAR *value = known ? name : L"Keyboard";
    size_t at = 0;
    for (; *value; ++value) {
        if (*value == L'&') label[at++] = L'&';
        label[at++] = *value;
    }
    label[at] = 0;
    if (!known || duplicate)
        swprintf(label + at, ARRAYSIZE(label) - at, L" (%08lX)", (unsigned long)(ULONG_PTR)layout);
    return AppendMenuW(menu, MF_STRING | (layout == current ? MF_CHECKED : 0),
                       (UINT_PTR)(index + 1), label) != 0;
}

static int panel_keyboard(PanelCancel *cancel) {
    DWORD pid = 0;
    HWND foreground = GetForegroundWindow();
    DWORD thread = foreground ? GetWindowThreadProcessId(foreground, &pid) : 0;
    if (!thread) return 0;
    HKL current = GetKeyboardLayout(thread);
    int capacity = GetKeyboardLayoutList(0, NULL);
    if (capacity <= 0 || capacity > 65534) return panel_launch(L"ms-settings:regionlanguage");
    HKL *layouts = calloc((size_t)capacity, sizeof(*layouts));
    if (!layouts) return 0;
    int count = GetKeyboardLayoutList(capacity, layouts);
    int success = 0;
    UINT choice = 0;
    HMENU menu = CreatePopupMenu();
    if (!menu || count <= 0 || count > capacity) goto done;
    for (int i = 0; i < count; ++i)
        if (!panel_layout_row(menu, layouts, count, i, current)) goto done;
    if (!AppendMenuW(menu, MF_SEPARATOR, 0, NULL) ||
        !AppendMenuW(menu, MF_STRING, (UINT_PTR)(count + 1), L"Language settings...") ||
        !panel_choose(menu, foreground, cancel, &choice)) goto done;
    if (!choice || (cancel->cancelled && cancel->cancelled(cancel->data))) {
        success = 1;
    } else if (choice == (UINT)count + 1) {
        success = panel_launch(L"ms-settings:regionlanguage");
    } else if (choice <= (UINT)count) {
        /* Never cycle layouts on open. Send a request only after a selection,
         * to the focused child of the original foreground application. */
        DWORD original_pid;
        GUITHREADINFO info = { .cbSize = sizeof(info) };
        if (GetWindowThreadProcessId(foreground, &original_pid) != thread ||
            original_pid != pid || !GetGUIThreadInfo(thread, &info)) goto done;
        HWND target = info.hwndFocus ? info.hwndFocus : foreground;
        if (panel_process(target) != pid || GetAncestor(target, GA_ROOT) != foreground) goto done;
        success = PostMessageW(target, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)layouts[choice-1]) != 0;
    }
done:
    if (menu) DestroyMenu(menu);
    free(layouts);
    return success;
}
#endif

int zsharp_desktop_open_panel_ex(const char *panel, int (*cancelled)(void *),
                                void *data, char *error, size_t size) {
    if (error && size) error[0] = 0;
    if (!panel || (strcmp(panel, "openWifi") && strcmp(panel, "openBluetooth") &&
                   strcmp(panel, "openTray") && strcmp(panel, "openKeyboardLayout")))
        return panel_error(error, size, "unknown desktop panel");
    if (getenv("ZSHARP_DESKTOP_DISABLE_ACTIONS"))
        return panel_error(error, size, "desktop actions are disabled for this test session");
    if (cancelled && cancelled(data))
        return panel_error(error, size, "desktop panel request was cancelled");
#ifdef _WIN32
    int tray = !strcmp(panel, "openTray");
    HRESULT init = CoInitializeEx(NULL, (tray ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED) |
                                        COINIT_DISABLE_OLE1DDE);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE)
        return panel_error(error, size, "could not initialize Windows desktop services");
    const char *failure = NULL;
    if (!strcmp(panel, "openWifi")) {
        if (!panel_launch(L"ms-availablenetworks:") && !panel_launch(L"ms-settings:network-wifi"))
            failure = "Windows could not open the available networks or Wi-Fi settings";
    } else if (!strcmp(panel, "openBluetooth")) {
        if (!panel_launch(L"ms-settings:bluetooth"))
            failure = "Windows could not open Bluetooth devices";
    } else if (tray) {
        if (!panel_overflow(SUCCEEDED(init)))
            failure = "Explorer's notification area overflow is unavailable";
    } else {
        PanelCancel cancel = {cancelled, data};
        if (!panel_keyboard(&cancel))
            failure = "Windows could not show the keyboard picker or deliver the selected layout";
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return !failure || panel_error(error, size, failure);
#else
    return panel_error(error, size, "native desktop panels require Windows");
#endif
}

int zsharp_desktop_open_panel(const char *panel, char *error, size_t size) {
    return zsharp_desktop_open_panel_ex(panel, NULL, NULL, error, size);
}
