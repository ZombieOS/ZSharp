#define _CRT_SECURE_NO_WARNINGS

#include "window.h"
#include "desktop/app_icon.h"

#include "paint.h"
#include "window_runtime.h"
#include "window_layout.h"
#include "style_transition.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

#include "media/audio_api.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define COBJMACROS
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <wincodec.h>
#include "zsharp_windows_icon.h"

typedef struct WindowControl {
    struct WindowState *state;
    HWND handle;
    WNDPROC native_proc;
    ZSharpUIElement *element;
    HBRUSH background;
    HFONT font;
    int owns_font;
    HBITMAP bitmap;
    HBITMAP displayed_bitmap;
    int bitmap_width;
    int bitmap_height;
    COLORREF text_color;
    COLORREF button_color;
    ZSharpPaint button_paint;
    int has_text_color;
    int has_button_color;
    int is_image_input;
    int is_package_input;
    int is_multiline;
    int placeholder_active;
    int filtering_input;
    int hovered;
    int draggable;
    int snap_button;
    int scroll_x, scroll_y, content_width, content_height;
    RECT layout_bounds;
    int layout_initialized;
    int text_dirty;
    int wrap_width, wrap_min_height, wrap_height;
    ZSharpStyleTween background_tween;
    ZSharpStyleTween text_tween;
    double transition_until;
} WindowControl;

typedef struct WindowGroup {
    struct WindowState *items;
    size_t count;
    size_t live;
    int pumping;
    HWND text_pending;
} WindowGroup;

typedef struct WindowState {
    WindowGroup *group;
    struct ZSharpWinPanel *panel;
    int counted;
    ZSharpProgram *program;
    const char *project_root;
    ZSharpWindowCallback callback;
    void *callback_data;
    HWND window;
    int custom_title;
    int has_caption_regions;
    WindowControl *caption_hover;
    HBRUSH window_background;
    HICON window_icon;
    NOTIFYICONDATAW tray_icon;
    UINT taskbar_created;
    int tray_registered;
    WindowControl *controls;
    size_t control_count;
    double scale;
    int screen_width;
    int screen_height;
    int layout_width;
    int layout_height;
    double rendered_scale;
    int scroll_y;
    int content_height;
    int vertical_scroll_visible;
    int transition_timer;
    int text_dirty;
    char callback_error[512];
    ZSharpPaint background_paint;
    ZSharpWindowRuntime runtime;
    DWORD ui_thread_id;
    volatile LONG closing;
    volatile LONG audio_result;
    char audio_error[512];
} WindowState;

typedef struct WindowPropertyRequest {
    WindowState *state;
    const char *path;
    ZSharpWindowValueType value_type;
    const char *text_value;
    ZSharpUIUnit unit;
    int result;
    char error[512];
} WindowPropertyRequest;

typedef struct WindowReadRequest {
    WindowState *state;
    const char *path;
    ZSharpWindowReadType value_type;
    char *text_value;
    int result;
    char error[512];
} WindowReadRequest;

typedef struct WindowQuitRequest {
    ZSharpApplicationQuitMode mode;
    int result;
    char error[512];
} WindowQuitRequest;

typedef struct WindowCommandRequest {
    const char *operation;
    int status;
    int result;
    char error[256];
} WindowCommandRequest;

static const char *WINDOW_CLASS_NAME = "ZombieOS.ZSharp.Window.1";
#define ZSHARP_WM_SET_PROPERTY (WM_APP + 37)
#define ZSHARP_WM_GET_PROPERTY (WM_APP + 38)
#define ZSHARP_WM_REQUEST_QUIT (WM_APP + 39)
#define ZSHARP_WM_TRAY_CALLBACK (WM_APP + 40)
#define ZSHARP_WM_PREPARE_AUDIO (WM_APP + 41)
#define ZSHARP_WM_TASK_FINISHED (WM_APP + 42)
#define ZSHARP_WM_WINDOW_COMMAND (WM_APP + 43)
#define ZSHARP_WM_FLUSH_TEXT (WM_APP + 44)
#define ZSHARP_TRAY_SHOW_COMMAND 1
#define ZSHARP_TRAY_EXIT_COMMAND 2
#define ZSHARP_PAINT_MARGIN 10

static void layout_controls(WindowState *state);
static int wrapped_text_height(WindowState *state, WindowControl *control,
                               int width, int fallback);
static void release_window_images(WindowState *state);
static void set_window_layer(WindowState *state);
static LRESULT CALLBACK container_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
static int panel_scroll_enabled(ZSharpUIElement *element, int horizontal);
static int set_window_property(void *data, const char *path,
                               ZSharpWindowValueType value_type,
                               const char *text_value, ZSharpUIUnit unit,
                               char *error, size_t error_size);
static int wait_with_window_events(void *data, const char *milliseconds,
                                   char *error, size_t error_size);
static int runtime_set_window_property(void *data, const char *path,
                                       ZSharpWindowValueType value_type,
                                       const char *text_value,
                                       ZSharpUIUnit unit, char *error,
                                       size_t error_size);
static int runtime_get_window_property(void *data, const char *path,
                                       ZSharpWindowReadType *value_type,
                                       char **text_value, char *error,
                                       size_t error_size);
static int window_is_cancelled(void *data);
static void window_request_close(void *data);
static int window_request_quit_ui(WindowState *state,
                                   ZSharpApplicationQuitMode mode,
                                   char *error, size_t error_size);

static int hex_value(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static ZSharpUIProperty *find_property(ZSharpUIElement *element,
                                       const char *name) {
    size_t index;
    for (index = 0; index < element->property_count; index++) {
        if (strcmp(element->properties[index].name, name) == 0) {
            return &element->properties[index];
        }
    }
    return NULL;
}

static ZSharpUIElement *find_design(ZSharpWindow *window) {
    size_t index;
    for (index = 0; index < window->element_count; index++) {
        if (window->elements[index].type == ZUI_DESIGN) {
            return &window->elements[index];
        }
    }
    return NULL;
}

static int status_property(ZSharpUIElement *element, const char *name,
                           int fallback) {
    ZSharpUIProperty *value = find_property(element, name);
    return value == NULL ? fallback : value->status_value;
}

static COLORREF parse_color(const char *text, COLORREF fallback) {
    uint32_t rgb, background = ((uint32_t)GetRValue(fallback) << 16) |
        ((uint32_t)GetGValue(fallback) << 8) | GetBValue(fallback);
    unsigned char alpha;
    if (!zsharp_color_parse(text, &rgb, &alpha)) return fallback;
    rgb = zsharp_color_over(rgb, alpha, background);
    return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

static COLORREF paint_first_color(const ZSharpPaint *paint,
                                  COLORREF fallback) {
    uint32_t color;
    if (paint == NULL || paint->color_count == 0) return fallback;
    if (zsharp_paint_alpha_sample(paint,0) == 0) return RGB(1,2,3);
    color = paint->colors[0];
    return RGB((color >> 16) & 0xffu, (color >> 8) & 0xffu,
               color & 0xffu);
}

static int background_is_opaque_solid(const WindowState *state) {
    return state->background_paint.kind == ZSHARP_PAINT_SOLID &&
           state->background_paint.color_count != 0 &&
           zsharp_paint_alpha_sample(&state->background_paint, 0) == 255;
}

static void paint_rectangle(HDC context, const RECT *area,
                            const ZSharpPaint *paint) {
    int width = area->right - area->left;
    int height = area->bottom - area->top;
    RECT clip;
    RECT dirty;
    int dirty_width;
    int dirty_height;
    uint32_t *pixels;
    BITMAPINFO info;
    int x;
    int y;
    int row;
    int rows_per_slice;
    double radians;
    double direction_x;
    double direction_y;
    double extent;
    if (paint == NULL || paint->color_count == 0 || width <= 0 || height <= 0 ||
        GetClipBox(context, &clip) <= NULLREGION ||
        !IntersectRect(&dirty, area, &clip))
        return;
    dirty_width = dirty.right - dirty.left;
    dirty_height = dirty.bottom - dirty.top;
    if (paint->kind == ZSHARP_PAINT_SOLID) {
        unsigned char alpha = zsharp_paint_alpha_sample(paint, 0);
        if (alpha == 0) return;
        if (alpha != 255) {
            HDC memory = CreateCompatibleDC(context);
            BITMAPINFO bitmap_info;
            void *bits = NULL;
            HBITMAP bitmap;
            memset(&bitmap_info, 0, sizeof(bitmap_info));
            bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bitmap_info.bmiHeader.biWidth = 1;
            bitmap_info.bmiHeader.biHeight = -1;
            bitmap_info.bmiHeader.biPlanes = 1;
            bitmap_info.bmiHeader.biBitCount = 32;
            bitmap = CreateDIBSection(context, &bitmap_info, DIB_RGB_COLORS, &bits, NULL, 0);
            if (memory != NULL && bitmap != NULL && bits != NULL) {
                BLENDFUNCTION blend = {AC_SRC_OVER, 0, alpha, 0};
                HGDIOBJ previous = SelectObject(memory, bitmap);
                *(uint32_t *)bits = paint->colors[0];
                GdiAlphaBlend(context, dirty.left, dirty.top, dirty_width, dirty_height,
                              memory, 0, 0, 1, 1, blend);
                SelectObject(memory, previous);
            }
            if (bitmap != NULL) DeleteObject(bitmap);
            if (memory != NULL) DeleteDC(memory);
            return;
        }
        HBRUSH brush = CreateSolidBrush(paint_first_color(paint, RGB(255,255,255)));
        if (brush != NULL) {
            FillRect(context, &dirty, brush);
            DeleteObject(brush);
        }
        return;
    }
    /* Keep large gradients bounded to a small scratch buffer, even when the
       whole window needs repainting after a resize or background change. */
    rows_per_slice = 16384 / dirty_width;
    if (rows_per_slice < 1) rows_per_slice = 1;
    if (rows_per_slice > dirty_height) rows_per_slice = dirty_height;
    pixels = malloc((size_t)dirty_width * (size_t)rows_per_slice * sizeof(*pixels));
    if (pixels == NULL) return;
    radians = paint->degrees * 3.14159265358979323846 / 180.0;
    direction_x = sin(radians);
    direction_y = -cos(radians);
    extent = fabs(direction_x) + fabs(direction_y);
    if (extent < 0.000001) extent = 1.0;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = dirty_width;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    for (row = 0; row < dirty_height; row += rows_per_slice) {
        int rows = dirty_height - row;
        if (rows > rows_per_slice) rows = rows_per_slice;
        for (y = 0; y < rows; y++) {
            double ny = ((double)y + row + (dirty.top - area->top) + 0.5) / height - 0.5;
            for (x = 0; x < dirty_width; x++) {
                double nx = ((double)x + (dirty.left - area->left) + 0.5) / width - 0.5;
                double position;
                uint32_t rgb;
                if (paint->kind == ZSHARP_PAINT_RADIAL) {
                    double focus_x = direction_x * 0.2;
                    double focus_y = direction_y * 0.2;
                    double far_x = 0.5 + fabs(focus_x);
                    double far_y = 0.5 + fabs(focus_y);
                    double radius = sqrt(far_x * far_x + far_y * far_y);
                    double dx = nx - focus_x;
                    double dy = ny - focus_y;
                    position = sqrt(dx * dx + dy * dy) / radius;
                } else {
                    position = 0.5 + (nx * direction_x + ny * direction_y) / extent;
                }
                rgb = zsharp_paint_sample(paint, position);
                pixels[(size_t)y * (size_t)dirty_width + (size_t)x] =
                    (rgb & 0x00ff00u) |
                    ((rgb & 0xff0000u) >> 16) |
                    ((rgb & 0x0000ffu) << 16);
            }
        }
        info.bmiHeader.biHeight = -rows;
        StretchDIBits(context, dirty.left, dirty.top + row, dirty_width, rows,
                      0, 0, dirty_width, rows, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
    }
    free(pixels);
}

static void paint_window_background(WindowState *state, HDC context,
                                    const RECT *area) {
    FillRect(context, area, state->window_background);
    if (!background_is_opaque_solid(state))
        paint_rectangle(context, area, &state->background_paint);
}

static void set_window_layer(WindowState *state) {
    ZSharpUIElement *design = find_design(&state->program->window);
    ZSharpUIProperty *opacity = design == NULL ? NULL : find_property(design, "opacity");
    double alpha = opacity == NULL ? 1 : strtod(opacity->text_value, NULL);
    int transparent = zsharp_paint_alpha_sample(&state->background_paint, 0) == 0;
    LONG_PTR style = GetWindowLongPtrA(state->window, GWL_EXSTYLE);
    if (!transparent && alpha >= 1 && !(style & WS_EX_LAYERED)) return;
    if (!(style & WS_EX_LAYERED))
        SetWindowLongPtrA(state->window, GWL_EXSTYLE, style | WS_EX_LAYERED);
    SetLayeredWindowAttributes(state->window, RGB(1, 2, 3), (BYTE)(alpha * 255 + 0.5),
                               LWA_ALPHA | (transparent ? LWA_COLORKEY : 0));
}

static void paint_control_backdrop(const WindowControl *control,
                                   const DRAWITEMSTRUCT *draw) {
    WindowState *state = control->state;
    RECT bounds;
    int saved = SaveDC(draw->hDC);
    if (saved == 0) return;
    GetClientRect(state->window, &bounds);
    MapWindowPoints(state->window, control->handle, (POINT *)&bounds, 2);
    IntersectClipRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                      draw->rcItem.right, draw->rcItem.bottom);
    paint_window_background(state, draw->hDC, &bounds);
    RestoreDC(draw->hDC, saved);
}

static void invalidate_bounds(HWND parent, RECT bounds) {
    RECT client;
    if (parent == NULL || IsRectEmpty(&bounds)) return;
    InflateRect(&bounds, ZSHARP_PAINT_MARGIN, ZSHARP_PAINT_MARGIN);
    GetClientRect(parent, &client);
    if (IntersectRect(&bounds, &bounds, &client))
        RedrawWindow(parent, &bounds, NULL,
                     RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_NOERASE);
}

static RECT control_bounds(HWND child, HWND parent) {
    RECT bounds = {0};
    if (GetWindowRect(child, &bounds))
        MapWindowPoints(NULL, parent, (POINT *)&bounds, 2);
    return bounds;
}

static double display_scale(void) {
    HDC screen = GetDC(NULL);
    double scale = 1.0;
    if (screen != NULL) {
        int dpi = GetDeviceCaps(screen, LOGPIXELSX);
        if (dpi > 0) scale = (double)dpi / 96.0;
        ReleaseDC(NULL, screen);
    }
    return scale;
}

static int measurement_pixels(const ZSharpUIProperty *property,
                              double scale, int fallback) {
    double value;
    if (property == NULL || property->text_value == NULL) return fallback;
    value = strtod(property->text_value, NULL);
    if (property->unit == ZUI_UNIT_ZU) value *= 4.0 * scale;
    return (int)(value < 0.0 ? value - 0.5 : value + 0.5);
}

#include "window_panels_win.h"

static char *join_path(const char *root, const char *relative) {
    size_t root_length = strlen(root);
    size_t relative_length = strlen(relative);
    if (relative[0] == '/' || relative[0] == '\\' ||
        (isalpha((unsigned char)relative[0]) && relative[1] == ':'))
        return zsharp_copy_text(relative, relative_length);
    int separator = root_length > 0 && root[root_length - 1] != '/' &&
                    root[root_length - 1] != '\\';
    char *path = (char *)malloc(root_length + (size_t)separator +
                               relative_length + 1);
    if (path == NULL) return NULL;
    memcpy(path, root, root_length);
    if (separator) path[root_length++] = '\\';
    memcpy(path + root_length, relative, relative_length + 1);
    return path;
}

static WCHAR *utf8_to_wide(const char *text) {
    int length;
    WCHAR *wide;
    if (text == NULL) return NULL;
    length = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (length == 0) {
        length = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
        if (length == 0) return NULL;
        wide = (WCHAR *)malloc((size_t)length * sizeof(*wide));
        if (wide != NULL)
            MultiByteToWideChar(CP_ACP, 0, text, -1, wide, length);
        return wide;
    }
    wide = (WCHAR *)malloc((size_t)length * sizeof(*wide));
    if (wide != NULL)
        MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, length);
    return wide;
}

static void set_window_text_utf8(HWND handle, const char *text) {
    WCHAR *wide = utf8_to_wide(text == NULL ? "" : text);
    if (wide != NULL) {
        SetWindowTextW(handle, wide);
        free(wide);
    }
}

static char *window_text_utf8(HWND handle) {
    int wide_length = GetWindowTextLengthW(handle);
    WCHAR *wide = (WCHAR *)malloc(((size_t)wide_length + 1) * sizeof(WCHAR));
    char *utf8;
    int utf8_length;
    if (wide == NULL) return NULL;
    GetWindowTextW(handle, wide, wide_length + 1);
    utf8_length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0,
                                     NULL, NULL);
    if (utf8_length <= 0) {
        free(wide);
        return NULL;
    }
    utf8 = (char *)malloc((size_t)utf8_length);
    if (utf8 != NULL)
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, utf8_length,
                            NULL, NULL);
    free(wide);
    return utf8;
}

static HBITMAP load_image_bitmap(const char *path, int requested_width,
                                 int requested_height) {
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *converter = NULL;
    IWICBitmapSource *source = NULL;
    WCHAR *wide_path = utf8_to_wide(path);
    BITMAPINFO bitmap_info;
    HBITMAP bitmap = NULL;
    void *pixels = NULL;
    UINT width = 0;
    UINT height = 0;
    UINT stride;
    UINT buffer_size;
    HRESULT initialized;
    HRESULT result;
    if (wide_path == NULL) return NULL;
    initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) {
        free(wide_path);
        return NULL;
    }
    result = CoCreateInstance(&CLSID_WICImagingFactory, NULL,
                              CLSCTX_INPROC_SERVER,
                              &IID_IWICImagingFactory, (void **)&factory);
    if (SUCCEEDED(result))
        result = IWICImagingFactory_CreateDecoderFromFilename(
            factory, wide_path, NULL, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(result)) result = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(result)) result = IWICBitmapFrameDecode_GetSize(frame, &width, &height);
    if (SUCCEEDED(result) && requested_width > 0 && requested_height > 0 &&
        (width != (UINT)requested_width || height != (UINT)requested_height)) {
        result = IWICImagingFactory_CreateBitmapScaler(factory, &scaler);
        if (SUCCEEDED(result))
            result = IWICBitmapScaler_Initialize(
                scaler, (IWICBitmapSource *)frame, (UINT)requested_width,
                (UINT)requested_height, WICBitmapInterpolationModeFant);
        if (SUCCEEDED(result)) {
            source = (IWICBitmapSource *)scaler;
            width = (UINT)requested_width;
            height = (UINT)requested_height;
        }
    } else if (SUCCEEDED(result)) {
        source = (IWICBitmapSource *)frame;
    }
    if (SUCCEEDED(result))
        result = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    if (SUCCEEDED(result))
        result = IWICFormatConverter_Initialize(
            converter, source, &GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, NULL, 0.0,
            WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(result) && width > 0 && height > 0 &&
        width <= UINT_MAX / 4u) {
        stride = width * 4u;
        if (height <= UINT_MAX / stride) {
            buffer_size = stride * height;
            memset(&bitmap_info, 0, sizeof(bitmap_info));
            bitmap_info.bmiHeader.biSize = sizeof(bitmap_info.bmiHeader);
            bitmap_info.bmiHeader.biWidth = (LONG)width;
            bitmap_info.bmiHeader.biHeight = -(LONG)height;
            bitmap_info.bmiHeader.biPlanes = 1;
            bitmap_info.bmiHeader.biBitCount = 32;
            bitmap_info.bmiHeader.biCompression = BI_RGB;
            bitmap = CreateDIBSection(NULL, &bitmap_info, DIB_RGB_COLORS,
                                      &pixels, NULL, 0);
            if (bitmap != NULL && FAILED(IWICFormatConverter_CopyPixels(
                    converter, NULL, stride, buffer_size,
                    (BYTE *)pixels))) {
                DeleteObject(bitmap);
                bitmap = NULL;
            }
        }
    }
    if (converter != NULL) IWICFormatConverter_Release(converter);
    if (scaler != NULL) IWICBitmapScaler_Release(scaler);
    if (frame != NULL) IWICBitmapFrameDecode_Release(frame);
    if (decoder != NULL) IWICBitmapDecoder_Release(decoder);
    if (factory != NULL) IWICImagingFactory_Release(factory);
    if (SUCCEEDED(initialized)) CoUninitialize();
    free(wide_path);
    return bitmap;
}

static HICON load_window_icon(const char *path, int size) {
    HBITMAP color = load_image_bitmap(path, size, size);
    HBITMAP mask;
    ICONINFO info;
    HICON icon;
    if (color == NULL) return NULL;
    mask = CreateBitmap(size, size, 1, 1, NULL);
    if (mask == NULL) {
        DeleteObject(color);
        return NULL;
    }
    memset(&info, 0, sizeof(info));
    info.fIcon = TRUE;
    info.hbmColor = color;
    info.hbmMask = mask;
    icon = CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

static DWORD icon_read_dword(const unsigned char *bytes) {
    return (DWORD)bytes[0] | ((DWORD)bytes[1] << 8) |
           ((DWORD)bytes[2] << 16) | ((DWORD)bytes[3] << 24);
}

static HICON load_embedded_window_icon(int size) {
    const unsigned char *image = zsharp_windows_icon;
    size_t entry_count = (size_t)image[4] | ((size_t)image[5] << 8);
    const unsigned char *best = NULL;
    int best_distance = INT_MAX;
    size_t entry;
    if (entry_count > (sizeof(zsharp_windows_icon) - 6) / 16) return NULL;
    for (entry = 0; entry < entry_count; entry++) {
        const unsigned char *directory = image + 6 + entry * 16;
        int width = directory[0] == 0 ? 256 : directory[0];
        int distance = abs(width - size);
        if (distance <= best_distance) {
            best = directory;
            best_distance = distance;
        }
    }
    if (best != NULL) {
        DWORD length = icon_read_dword(best + 8);
        DWORD offset = icon_read_dword(best + 12);
        /* CreateIconFromResourceEx takes an aligned DIB, without the ICO directory. */
        if (offset % 4 == 0 && offset <= sizeof(zsharp_windows_icon) &&
            length >= 40 && length <= sizeof(zsharp_windows_icon) - offset)
            return CreateIconFromResourceEx((PBYTE)(image + offset), length,
                                            TRUE, 0x00030000, size, size,
                                            LR_DEFAULTCOLOR);
    }
    return NULL;
}

static HICON initial_window_icon(const char *project_root, const char *project_id,
                                 const char *legacy, int size) {
    char *path = zsharp_app_icon_custom_for_window(project_root, project_id, legacy);
    HICON icon = path == NULL ? NULL : load_window_icon(path, size);
    free(path);
    if (icon != NULL) return icon;
    path = zsharp_app_icon_default_override();
    icon = path == NULL ? NULL : load_window_icon(path, size);
    free(path);
    return icon != NULL ? icon : load_embedded_window_icon(size);
}

static WindowControl *find_control(WindowState *state, HWND handle) {
    size_t index;
    for (index = 0; index < state->control_count; index++) {
        if (state->controls[index].handle == handle) {
            return &state->controls[index];
        }
    }
    return NULL;
}

/* Use the window manager for drags, edge resizing, system menus and Snap.
 * ChildWindowFromPointEx follows the actual HWND stacking/clipping order
 * without recursively sending WM_NCHITTEST to our subclassed children. */
static int caption_hit(WindowState *state, LPARAM lparam, WindowControl **target) {
    HWND parent = state->window;
    POINT screen = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
    POINT point = screen;
    RECT bounds;
    if (target) *target = NULL;
    ScreenToClient(parent, &point);
    GetClientRect(parent, &bounds);
    if (!PtInRect(&bounds, point)) return HTNOWHERE;
    LONG_PTR style = GetWindowLongPtrW(parent, GWL_STYLE);
    if (state->custom_title && (style & WS_THICKFRAME) && !IsZoomed(parent)) {
        int pad = GetSystemMetrics(SM_CXPADDEDBORDER);
        int x = GetSystemMetrics(SM_CXFRAME) + pad;
        int y = GetSystemMetrics(SM_CYFRAME) + pad;
        int left = point.x < x, right = point.x >= bounds.right - x && !(style & WS_VSCROLL);
        if (point.y < y) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (point.y >= bounds.bottom - y)
            return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left || right) return left ? HTLEFT : HTRIGHT;
    }
    WindowControl *control = NULL;
    for (;;) {
        HWND child = ChildWindowFromPointEx(parent, point, CWP_SKIPINVISIBLE);
        if (!child || child == parent) break;
        control = find_control(state, child);
        if (!control || !IsWindowEnabled(child)) return HTCLIENT;
        if (control->element->type != ZUI_CONTAINER) break;
        parent = child;
        point = screen;
        ScreenToClient(parent, &point);
        GetClientRect(parent, &bounds);
        if (!PtInRect(&bounds, point)) return HTCLIENT; /* panel scrollbar */
    }
    if (control && control->snap_button && (style & WS_MAXIMIZEBOX)) {
        if (target) *target = control;
        return HTMAXBUTTON;
    }
    return control && control->draggable ? HTCAPTION : HTCLIENT;
}

/* A native child HWND can cover a caption or resize edge. Let Windows
 * continue its hit test through that child to the top-level window. */
static int child_passes_hit(WindowControl *control, LPARAM lparam) {
    if (!control || !control->state->has_caption_regions) return 0;
    int hit = caption_hit(control->state, lparam, NULL);
    return hit != HTCLIENT && hit != HTNOWHERE;
}

static LRESULT CALLBACK frame_child_proc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam) {
    WindowControl *control = (WindowControl *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_NCHITTEST && child_passes_hit(control, lparam)) return HTTRANSPARENT;
    return CallWindowProcW(control->native_proc, window, message, wparam, lparam);
}

static void caption_hover(WindowState *state, WindowControl *next) {
    if (state->caption_hover == next) return;
    if (state->caption_hover) {
        state->caption_hover->hovered = 0;
        InvalidateRect(state->caption_hover->handle, NULL, FALSE);
    }
    state->caption_hover = next;
    if (next) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_NONCLIENT | TME_LEAVE, state->window, 0};
        TrackMouseEvent(&track);
        next->hovered = 1;
        InvalidateRect(next->handle, NULL, FALSE);
    }
}

/* Keep WS_CAPTION and WS_THICKFRAME semantics, extending only a one-pixel
 * DWM frame so the compositor can still draw the system shadow. */
static void extend_custom_frame(HWND window) {
    HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwm) return;
    typeof(&DwmExtendFrameIntoClientArea) extend =
        (typeof(&DwmExtendFrameIntoClientArea))GetProcAddress(dwm, "DwmExtendFrameIntoClientArea");
    MARGINS inset = {1, 1, 1, 1};
    if (extend) extend(window, &inset);
    FreeLibrary(dwm);
}

static WindowControl *find_dropdown_part(WindowState *state, HWND handle) {
    size_t index;
    WindowControl *direct = find_control(state, handle);
    if (direct != NULL) return direct;
    for (index = 0; index < state->control_count; index++) {
        COMBOBOXINFO info;
        WindowControl *control = &state->controls[index];
        if (control->element->type != ZUI_DROPDOWN) continue;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (GetComboBoxInfo(control->handle, &info) &&
            (info.hwndItem == handle || info.hwndList == handle))
            return control;
    }
    return NULL;
}

static void schedule_transition(WindowControl *control,
                                const ZSharpStyleTween *tween,
                                double now, double duration) {
    WindowState *state = control->state;
    double end = tween->started + duration;
    size_t i;
    if (end <= now) return;
    for (i = 0; i < sizeof(tween->from) / sizeof(tween->from[0]); i++)
        if (tween->from[i] != tween->target[i]) break;
    if (i == sizeof(tween->from) / sizeof(tween->from[0])) return;
    if (end > control->transition_until) control->transition_until = end;
    if (!state->transition_timer && SetTimer(state->window, 2, 16, NULL))
        state->transition_timer = 1;
}

static void paint_active_transitions(WindowState *state) {
    double now = GetTickCount64() / 1000.0;
    int pending = 0;
    size_t i;
    for (i = 0; i < state->control_count; i++) {
        WindowControl *control = &state->controls[i];
        if (control->transition_until == 0) continue;
        if (IsWindowVisible(control->handle) && !IsIconic(state->window)) {
            InvalidateRect(control->handle, NULL, FALSE);
            if (control->transition_until > now) {
                pending = 1;
                continue;
            }
        }
        control->transition_until = 0;
    }
    if (!pending) {
        KillTimer(state->window, 2);
        state->transition_timer = 0;
    }
}

static LRESULT CALLBACK button_proc(HWND window, UINT message,
                                    WPARAM wparam, LPARAM lparam) {
    WindowControl *control = (WindowControl *)GetWindowLongPtrW(window, GWLP_USERDATA);
    LRESULT handled;
    if (control && win_panel_button(control, window, message, wparam, lparam, &handled)) return handled;
    if (message == WM_NCHITTEST && child_passes_hit(control, lparam)) return HTTRANSPARENT;
    if (message == WM_MOUSEMOVE && !control->hovered) {
        POINT cursor;
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
        if (GetCursorPos(&cursor) && WindowFromPoint(cursor) == window &&
            TrackMouseEvent(&track)) {
            control->hovered = 1;
            InvalidateRect(window, NULL, FALSE);
        }
    } else if (message == WM_MOUSELEAVE && control->hovered) {
        control->hovered = 0;
        InvalidateRect(window, NULL, FALSE);
    } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        InvalidateRect(window, NULL, FALSE);
    } else if (message == WM_SHOWWINDOW && !wparam) {
        control->hovered = 0;
    }
    return CallWindowProcW(control->native_proc, window, message, wparam, lparam);
}

static void show_callback_error(WindowState *state, const char *message) {
    MessageBoxA(state->window, message, "Z# callback error",
                MB_OK | MB_ICONERROR);
}

#include "window_fullscreen_win.h"

static void run_callback(WindowState *state, ZSharpUIElement *element,
                         const char *button) {
    ZSharpUIProperty *target = find_property(element, button);
    if (target == NULL || target->text_value == NULL ||
        target->text_value[0] == '\0') return;
    state->callback_error[0] = '\0';
    if (!state->callback(state->callback_data, target->text_value,
                         &state->runtime,
                         state->callback_error,
                         sizeof(state->callback_error))) {
        show_callback_error(
            state, state->callback_error[0] == '\0'
                       ? "The Z# callback failed."
                       : state->callback_error);
    }
}

static size_t input_utf8_bytes(const char *text) {
    unsigned char first = (unsigned char)text[0];
    if (first < 0x80u) return first == 0 ? 0u : 1u;
    if ((first & 0xe0u) == 0xc0u) return 2u;
    if ((first & 0xf0u) == 0xe0u) return 3u;
    if ((first & 0xf8u) == 0xf0u) return 4u;
    return 1u;
}

static int input_character_allowed(const ZSharpUIProperty *allowed,
                                   const char *character, size_t bytes) {
    size_t index;
    if (allowed == NULL) return 1;
    for (index = 0; index < allowed->item_count; index++) {
        const char *item = allowed->items[index];
        if (strlen(item) != bytes) continue;
        if (bytes == 1 && isalpha((unsigned char)item[0]) &&
            isalpha((unsigned char)character[0])) {
            if (tolower((unsigned char)item[0]) ==
                tolower((unsigned char)character[0])) return 1;
        } else if (memcmp(item, character, bytes) == 0) {
            return 1;
        }
    }
    return 0;
}

static char *filter_input_text(WindowControl *control, const char *source,
                               int *changed) {
    ZSharpUIProperty *allowed = find_property(control->element,
                                               "allowedCharacters");
    ZSharpUIProperty *transform = find_property(control->element,
                                                 "textTransform");
    size_t length = strlen(source), input = 0, output = 0;
    char *filtered = (char *)malloc(length + 1);
    if (filtered == NULL) return NULL;
    *changed = 0;
    while (input < length) {
        size_t bytes = input_utf8_bytes(source + input);
        size_t index;
        if (input + bytes > length) bytes = 1;
        if (!input_character_allowed(allowed, source + input, bytes)) {
            *changed = 1;
            input += bytes;
            continue;
        }
        for (index = 0; index < bytes; index++)
            filtered[output + index] = source[input + index];
        if (bytes == 1 && transform != NULL) {
            unsigned char value = (unsigned char)filtered[output];
            if (strcmp(transform->text_value, "uppercase") == 0)
                filtered[output] = (char)toupper(value);
            else if (strcmp(transform->text_value, "lowercase") == 0)
                filtered[output] = (char)tolower(value);
            if (filtered[output] != source[input]) *changed = 1;
        }
        output += bytes;
        input += bytes;
    }
    filtered[output] = '\0';
    return filtered;
}

static void update_input_contents(WindowControl *control) {
    ZSharpUIProperty *contents = find_property(control->element, "contents");
    char *text;
    if (contents == NULL || control->handle == NULL) return;
    if (control->placeholder_active) {
        text = zsharp_copy_text("", 0);
        if (text == NULL) return;
        free(contents->text_value);
        contents->text_value = text;
        return;
    }
    text = window_text_utf8(control->handle);
    if (text == NULL) return;
    if (!control->filtering_input) {
        int changed = 0;
        char *filtered = filter_input_text(control, text, &changed);
        if (filtered != NULL && changed) {
            DWORD selection_start = 0;
            DWORD selection_end = 0;
            size_t removed = strlen(text) - strlen(filtered);
            SendMessageA(control->handle, EM_GETSEL,
                         (WPARAM)&selection_start, (LPARAM)&selection_end);
            control->filtering_input = 1;
            set_window_text_utf8(control->handle, filtered);
            control->filtering_input = 0;
            selection_start = removed > selection_start
                ? 0 : selection_start - (DWORD)removed;
            selection_end = selection_start;
            SendMessageA(control->handle, EM_SETSEL,
                         selection_start, selection_end);
            free(text);
            text = filtered;
        } else {
            free(filtered);
        }
    }
    free(contents->text_value);
    contents->text_value = text;
}

static void update_multiline_scrollbar(WindowControl *control) {
    RECT area;
    HDC context;
    TEXTMETRICA metrics;
    LRESULT lines;
    int line_height = 16;
    int visible_lines;
    if (control == NULL || !control->is_multiline ||
        control->handle == NULL) return;
    GetClientRect(control->handle, &area);
    context = GetDC(control->handle);
    if (context != NULL) {
        HGDIOBJ previous = SelectObject(context, control->font);
        if (GetTextMetricsA(context, &metrics))
            line_height = metrics.tmHeight + metrics.tmExternalLeading;
        SelectObject(context, previous);
        ReleaseDC(control->handle, context);
    }
    if (line_height < 1) line_height = 1;
    visible_lines = (area.bottom - area.top) / line_height;
    if (visible_lines < 1) visible_lines = 1;
    lines = SendMessageA(control->handle, EM_GETLINECOUNT, 0, 0);
    ShowScrollBar(control->handle, SB_VERT, lines > visible_lines);
}

static BOOL open_file_dialog(OPENFILENAMEA *dialog) {
    /* comdlg32 and its shell helpers are only needed during a file picker. */
    HRESULT initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BOOL selected = FALSE;
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return FALSE;
    HMODULE library = LoadLibraryExW(L"comdlg32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library != NULL) {
        typeof(&GetOpenFileNameA) choose =
            (typeof(&GetOpenFileNameA))GetProcAddress(library, "GetOpenFileNameA");
        if (choose != NULL) selected = choose(dialog);
        FreeLibrary(library);
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return selected;
}

static void choose_image(WindowState *state, WindowControl *control) {
    OPENFILENAMEA dialog;
    char file[MAX_PATH] = {0};
    ZSharpUIProperty *contents;
    memset(&dialog, 0, sizeof(dialog));
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = state->window;
    dialog.lpstrFile = file;
    dialog.nMaxFile = sizeof(file);
    dialog.lpstrFilter =
        "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0All files\0*.*\0\0";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!open_file_dialog(&dialog)) return;
    contents = find_property(control->element, "contents");
    if (contents != NULL) {
        free(contents->text_value);
        contents->text_value =
            zsharp_copy_text(file, strlen(file));
    }
    SetWindowTextA(control->handle, file);
}

static void choose_package(WindowState *state, WindowControl *control) {
    OPENFILENAMEA dialog;
    char file[MAX_PATH] = {0};
    ZSharpUIProperty *contents;
    memset(&dialog, 0, sizeof(dialog));
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = state->window;
    dialog.lpstrFile = file;
    dialog.nMaxFile = sizeof(file);
    dialog.lpstrFilter =
        "Z# packages (*.zapp;*.zgame)\0*.zapp;*.zgame\0\0";
    dialog.lpstrDefExt = "zapp";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
                   OFN_HIDEREADONLY;
    if (!open_file_dialog(&dialog)) return;
    contents = find_property(control->element, "contents");
    if (contents != NULL) {
        free(contents->text_value);
        contents->text_value = zsharp_copy_text(file, strlen(file));
    }
    SetWindowTextA(control->handle, file);
}

static void set_vertical_scroll(WindowState *state, int position) {
    int maximum;
    RECT area;
    GetClientRect(state->window, &area);
    maximum = state->content_height - (area.bottom - area.top);
    if (maximum < 0) maximum = 0;
    if (position < 0) position = 0;
    if (position > maximum) position = maximum;
    if (position == state->scroll_y) return;
    state->scroll_y = position;
    layout_controls(state);
}

static void remove_window_tray(WindowState *state) {
    if (state->tray_registered)
        Shell_NotifyIconW(NIM_DELETE, &state->tray_icon);
    state->tray_registered = 0;
}

static void close_window_group(void *data) {
    WindowGroup *group = ((WindowState *)data)->group;
    for (size_t i = 0; i < group->count; ++i)
        if (!window_is_cancelled(&group->items[i])) window_request_close(&group->items[i]);
}

static void restore_window_from_tray(WindowState *owner) {
    for (size_t i = 0; i < owner->group->count; ++i) {
        WindowState *state = &owner->group->items[i];
        if (window_is_cancelled(state) || (!state->panel->after_tray && state != owner)) continue;
        if (!win_panel_from_tray(state, state->callback_error, sizeof(state->callback_error))) {
            show_callback_error(state, state->callback_error);
            continue;
        }
        if (!IsWindowVisible(state->window)) continue;
        if (IsIconic(state->window))
            ShowWindow(state->window, win_panel_no_activate(state) ? SW_SHOWNOACTIVATE : SW_RESTORE);
        layout_controls(state);
        UpdateWindow(state->window);
    }
    if (IsWindowVisible(owner->window) && !win_panel_no_activate(owner)) SetForegroundWindow(owner->window);
}

/* Only the window's UI thread owns the icon and its menu. Shell_NotifyIcon
 * copies the icon, so later replacement of the app's HICON is safe. */
static int update_window_tray(WindowState *state,
                               char *error, size_t error_size) {
    NOTIFYICONDATAW icon;
    int added = !state->tray_registered;
    DWORD failure;
    memset(&icon, 0, sizeof(icon));
    icon.cbSize = sizeof(icon);
    icon.hWnd = state->window;
    icon.uID = 1;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = ZSHARP_WM_TRAY_CALLBACK;
    icon.hIcon = state->window_icon;
    if (icon.hIcon == NULL)
        icon.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    GetWindowTextW(state->window, icon.szTip,
                   (int)(sizeof(icon.szTip) / sizeof(icon.szTip[0])));
    if (icon.szTip[0] == L'\0')
        lstrcpynW(icon.szTip, L"Z# application",
                  (int)(sizeof(icon.szTip) / sizeof(icon.szTip[0])));
    SetLastError(ERROR_SUCCESS);
    if (!Shell_NotifyIconW(added ? NIM_ADD : NIM_MODIFY, &icon)) {
        /* An icon can disappear independently when Explorer restarts. */
        if (added || !Shell_NotifyIconW(NIM_ADD, &icon)) {
            failure = GetLastError();
            if (state->panel->after_tray) restore_window_from_tray(state);
            remove_window_tray(state);
            if (error != NULL && error_size != 0)
                snprintf(error, error_size,
                         "could not create the application's tray icon "
                         "(Windows error %lu)", (unsigned long)failure);
            return 0;
        }
        added = 1;
    }
    state->tray_icon = icon;
    state->tray_registered = 1;
    if (added) {
        state->tray_icon.uVersion = NOTIFYICON_VERSION_4;
        /* Older shells may reject version 4; callbacks below also accept the
         * legacy event codes, so the successfully created icon still works. */
        Shell_NotifyIconW(NIM_SETVERSION, &state->tray_icon);
    }
    return 1;
}

static void show_window_tray_menu(WindowState *state) {
    HMENU menu;
    POINT position;
    UINT command;
    if (window_is_cancelled(state)) return;
    menu = CreatePopupMenu();
    if (menu == NULL ||
        !AppendMenuW(menu, MF_STRING, ZSHARP_TRAY_SHOW_COMMAND, L"Show") ||
        !AppendMenuW(menu, MF_SEPARATOR, 0, NULL) ||
        !AppendMenuW(menu, MF_STRING, ZSHARP_TRAY_EXIT_COMMAND, L"Exit") ||
        !GetCursorPos(&position)) {
        if (menu != NULL) DestroyMenu(menu);
        restore_window_from_tray(state);
        return;
    }
    SetForegroundWindow(state->window);
    command = (UINT)TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON |
              TPM_BOTTOMALIGN | TPM_LEFTALIGN,
        position.x, position.y, 0, state->window, NULL);
    DestroyMenu(menu);
    /* A benign posted message lets the shell dismiss a cancelled menu. */
    PostMessageA(state->window, WM_NULL, 0, 0);
    if (command == ZSHARP_TRAY_SHOW_COMMAND)
        restore_window_from_tray(state);
    else if (command == ZSHARP_TRAY_EXIT_COMMAND)
        close_window_group(state);
    else if (state->tray_registered)
        Shell_NotifyIconW(NIM_SETFOCUS, &state->tray_icon);
}

static int window_request_quit_ui(WindowState *state,
                                   ZSharpApplicationQuitMode mode,
                                   char *error, size_t error_size) {
    if (window_is_cancelled(state) || !IsWindow(state->window)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    if (mode == ZAPPLICATION_QUIT_REGULAR) {
        close_window_group(state);
        return 1;
    }
    if (mode != ZAPPLICATION_QUIT_TRAY) {
        snprintf(error, error_size, "unknown application quit mode");
        return 0;
    }
    if (state->taskbar_created == 0) {
        snprintf(error, error_size,
                 "could not register Windows tray recovery messages");
        return 0;
    }
    /* Never hide the only reachable window until the shell accepts its icon. */
    if (!update_window_tray(state, error, error_size)) return 0;
    for (size_t i = 0; i < state->group->count; ++i) {
        WindowState *member = &state->group->items[i];
        if (window_is_cancelled(member)) continue;
        if (member != state && member->tray_registered) remove_window_tray(member);
        win_panel_to_tray(member);
        release_window_images(member);
    }
    return 1;
}

static void prepare_window_audio_ui(WindowState *state) {
    if (InterlockedCompareExchange(&state->audio_result, 0, 0) == 0) {
        int ok = zsharp_audio_prepare(state->audio_error, sizeof(state->audio_error));
        InterlockedExchange(&state->audio_result, ok ? 1 : -1);
    }
}

static int window_command_ui(WindowState *state, const char *operation, int *status,
                             char *error, size_t error_size) {
    HWND window = state->window;
    *status = 0;
    if (window_is_cancelled(state) || !IsWindow(window)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    if (win_panel_query(state, operation, status)) return 1;
    if (!strcmp(operation, "isFullscreenCovered")) *status = win_fullscreen_covered(state);
    else if (!strcmp(operation, "watchFullscreen"))
        return win_fullscreen_watch(state, error, error_size);
    else if (!strcmp(operation, "unwatchFullscreen")) win_fullscreen_unwatch(state);
    else if (!strcmp(operation, "isVisible")) *status = IsWindowVisible(window) != 0;
    else if (!strcmp(operation, "show")) {
        if (!win_panel_show(state, error, error_size)) return 0;
        if (!state->panel->after_tray) layout_controls(state);
    } else if (!strcmp(operation, "hide") || !strcmp(operation, "hidePreservingWorkArea")) {
        win_panel_hide_mode(state, strcmp(operation, "hide") != 0);
        release_window_images(state);
    } else if (!strcmp(operation, "isMaximized")) *status = IsZoomed(window) != 0;
    else if (!strcmp(operation, "isMinimized")) *status = IsIconic(window) != 0;
    else if (!strcmp(operation, "isFocused"))
        *status = !IsIconic(window) && GetForegroundWindow() == window;
    else if (!strcmp(operation, "close")) window_request_close(state);
    else if (!strcmp(operation, "minimize")) {
        if (!state->panel->after_tray)
            ShowWindow(window, win_panel_no_activate(state) ? SW_SHOWMINNOACTIVE : SW_MINIMIZE);
    }
    else if (!strcmp(operation, "restore")) {
        if (state->panel->after_tray) restore_window_from_tray(state);
        else {
            if (!IsWindowVisible(window) && !win_panel_show(state, error, error_size)) return 0;
            ShowWindow(window, win_panel_no_activate(state) ? SW_SHOWNOACTIVATE : SW_RESTORE);
            layout_controls(state);
        }
    } else if (!strcmp(operation, "maximize") || !strcmp(operation, "toggleMaximize")) {
        if (state->panel->after_tray) restore_window_from_tray(state);
        if (!IsWindowVisible(window) && !win_panel_show(state, error, error_size)) return 0;
        if (IsZoomed(window) && !strcmp(operation, "toggleMaximize"))
            ShowWindow(window, win_panel_no_activate(state) ? SW_SHOWNOACTIVATE : SW_RESTORE);
        else if (GetWindowLongPtrW(window, GWL_STYLE) & WS_MAXIMIZEBOX)
            win_panel_maximize(state);
    } else {
        snprintf(error, error_size, "unknown Window command '%s'", operation);
        return 0;
    }
    return 1;
}

static int runtime_window_command(void *data, const char *operation, int *status,
                                  char *error, size_t error_size) {
    WindowState *state = data;
    if (!state || window_is_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    if (GetCurrentThreadId() == state->ui_thread_id)
        return window_command_ui(state, operation, status, error, error_size);
    /* Synchronous dispatch lets the same task query the new state immediately.
     * Close only posts WM_CLOSE, so joining tasks never blocks this send. */
    WindowCommandRequest request = {0};
    request.operation = operation;
    SendMessageA(state->window, ZSHARP_WM_WINDOW_COMMAND, 0, (LPARAM)&request);
    if (!request.result)
        snprintf(error, error_size, "%s", *request.error ? request.error : "the window is closing");
    *status = request.status;
    return request.result;
}

/* Model writes remain synchronous. Collapse bursts of label and button
 * changes into one UI pass, using only the latest model value. Text input
 * edits stay immediate because they can be read back or move the caret. */
static void flush_group_text(WindowGroup *group) {
    group->text_pending = NULL;
    for (size_t i = 0; i < group->count; ++i) {
        WindowState *state = &group->items[i];
        if (!state->text_dirty || window_is_cancelled(state)) continue;
        int layout = 0;
        state->text_dirty = 0;
        for (size_t j = 0; j < state->control_count; ++j) {
            WindowControl *control = &state->controls[j];
            if (!control->text_dirty) continue;
            control->text_dirty = 0;
            int label = control->element->type == ZUI_TEXT;
            ZSharpUIProperty *property = find_property(control->element, label ? "content" : "text");
            if (!property) continue;
            /* STATIC and BUTTON may draw synchronously on WM_SETTEXT. Only
             * suspend visible controls, since enabling redraw can unhide one. */
            int visible = IsWindowVisible(control->handle);
            if (visible) SendMessageW(control->handle, WM_SETREDRAW, FALSE, 0);
            set_window_text_utf8(control->handle, property->text_value);
            if (visible) SendMessageW(control->handle, WM_SETREDRAW, TRUE, 0);
            if (label) {
                int width = control->wrap_width, height = control->wrap_height;
                control->wrap_width = 0;
                /* Clocks and counters usually keep the same line count.
                 * Only reflow siblings when the label changes height. */
                if (visible && !layout && (width <= 0 || wrapped_text_height(
                        state, control, width, control->wrap_min_height) != height))
                    layout = 1;
            }
            if (visible) {
                HWND parent = GetParent(control->handle);
                invalidate_bounds(parent, control_bounds(control->handle, parent));
            }
        }
        if (layout && IsWindowVisible(state->window)) layout_controls(state);
    }
}

static void queue_control_text(WindowState *state, WindowControl *control) {
    WindowGroup *group = state->group;
    state->text_dirty = control->text_dirty = 1;
    if (group->text_pending) return;
    if (PostMessageA(state->window, ZSHARP_WM_FLUSH_TEXT, 0, 0))
        group->text_pending = state->window;
    else flush_group_text(group);
}

static void activate_button(WindowState *state, WindowControl *control) {
    ZSharpUIProperty *command = find_property(control->element, "windowControl");
    ZSharpUIProperty *left = find_property(control->element, "left");
    if (command && command->text_value && (!left || !left->text_value || !*left->text_value)) {
        int ignored;
        const char *operation = command->text_value;
        if (!strcmp(operation, "maximize")) operation = "toggleMaximize";
        window_command_ui(state, operation, &ignored, state->callback_error, sizeof(state->callback_error));
    } else run_callback(state, control->element, "left");
}

static void custom_client_rect(HWND window, RECT *rect) {
    /* The OS maximizes the outer frame slightly past the work area. Keep its
     * native placement and restrict content to the visible part of this monitor. */
    if (IsZoomed(window)) {
        MONITORINFO monitor = {0};
        monitor.cbSize = sizeof(monitor);
        RECT visible;
        if (GetMonitorInfoW(MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST), &monitor) &&
            IntersectRect(&visible, rect, &monitor.rcWork))
            *rect = visible;
    }
    if (GetWindowLongPtrW(window, GWL_STYLE) & WS_VSCROLL)
        rect->right -= GetSystemMetrics(SM_CXVSCROLL);
}

static LRESULT CALLBACK window_proc(HWND window, UINT message,
                                    WPARAM wparam, LPARAM lparam) {
    WindowState *state =
        (WindowState *)GetWindowLongPtrA(window, GWLP_USERDATA);
    if (message == WM_NCCREATE) {
        CREATESTRUCTA *create = (CREATESTRUCTA *)lparam;
        state = (WindowState *)create->lpCreateParams;
        SetWindowLongPtrA(window, GWLP_USERDATA, (LONG_PTR)state);
        state->window = window;
    }
    if (state == NULL) return DefWindowProcA(window, message, wparam, lparam);
    if (win_fullscreen_message(state, message, wparam)) return 0;
    LRESULT handled;
    if (win_panel_message(state, window, message, wparam, lparam, &handled)) return handled;
    if (state->taskbar_created != 0 && message == state->taskbar_created) {
        if (state->tray_registered && !window_is_cancelled(state)) {
            char ignored[256];
            state->tray_registered = 0;
            update_window_tray(state, ignored, sizeof(ignored));
        }
        return 0;
    }
    switch (message) {
        case WM_NCCALCSIZE:
            if (state->custom_title) {
                /* Both RECT and NCCALCSIZE_PARAMS start with the proposed bounds. */
                custom_client_rect(window, wparam ? &((NCCALCSIZE_PARAMS *)lparam)->rgrc[0]
                                                    : (RECT *)lparam);
                return 0;
            }
            break;
        case WM_ACTIVATE:
        case WM_DWMCOMPOSITIONCHANGED:
            if (state->custom_title) extend_custom_frame(window);
            break;
        case WM_NCHITTEST:
            if (state->has_caption_regions) {
                int hit = caption_hit(state, lparam, NULL);
                if (hit != HTNOWHERE) return hit;
            }
            break;
        case WM_NCMOUSEMOVE:
            if (state->has_caption_regions) {
                WindowControl *button = NULL;
                if (wparam == HTMAXBUTTON) caption_hit(state, lparam, &button);
                caption_hover(state, button);
            }
            break;
        case WM_NCMOUSELEAVE:
            caption_hover(state, NULL);
            break;
        case WM_NCLBUTTONDBLCLK:
            if (state->custom_title && wparam == HTCAPTION) {
                if (GetWindowLongPtrW(window, GWL_STYLE) & WS_MAXIMIZEBOX) {
                    int ignored;
                    window_command_ui(state, "toggleMaximize", &ignored,
                                      state->callback_error, sizeof(state->callback_error));
                }
                return 0;
            }
            /* fall through */
        case WM_NCLBUTTONDOWN:
            if (wparam == HTMAXBUTTON && state->has_caption_regions) {
                WindowControl *button = NULL;
                if (caption_hit(state, lparam, &button) == HTMAXBUTTON && button) {
                    /* Give the actual BUTTON its normal capture and BN_CLICKED
                     * path. Dragging out before release cancels the click. */
                    POINT p = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
                    ScreenToClient(button->handle, &p);
                    return SendMessageW(button->handle, WM_LBUTTONDOWN, MK_LBUTTON,
                                        MAKELPARAM(p.x, p.y));
                }
            }
            break;
        case ZSHARP_WM_FLUSH_TEXT:
            if (state->group->text_pending == window) flush_group_text(state->group);
            return 0;
        case ZSHARP_WM_WINDOW_COMMAND: {
            WindowCommandRequest *request = (WindowCommandRequest *)lparam;
            if (!request) return 0;
            request->result = window_command_ui(state, request->operation, &request->status,
                                                request->error, sizeof(request->error));
            return request->result;
        }
        case ZSHARP_WM_PREPARE_AUDIO:
            if (!window_is_cancelled(state)) prepare_window_audio_ui(state);
            return 0;
        case ZSHARP_WM_TASK_FINISHED:
            if (!window_is_cancelled(state) &&
                !state->callback(state->callback_data, ZSHARP_WINDOW_TASKS_REAP,
                                 &state->runtime, state->callback_error,
                                 sizeof(state->callback_error)))
                show_callback_error(state, state->callback_error);
            return 0;
        case ZSHARP_WM_REQUEST_QUIT: {
            WindowQuitRequest *request = (WindowQuitRequest *)lparam;
            if (request == NULL) return 0;
            request->result = window_request_quit_ui(
                state, request->mode, request->error, sizeof(request->error));
            return request->result;
        }
        case ZSHARP_WM_TRAY_CALLBACK: {
            UINT event = LOWORD(lparam);
            if (!state->tray_registered || window_is_cancelled(state)) return 0;
            if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU)
                show_window_tray_menu(state);
            else if (event == WM_LBUTTONDBLCLK || event == NIN_SELECT ||
                     event == NIN_KEYSELECT)
                restore_window_from_tray(state);
            return 0;
        }
        case ZSHARP_WM_SET_PROPERTY: {
            WindowPropertyRequest *request =
                (WindowPropertyRequest *)lparam;
            if (request == NULL) return 0;
            if (window_is_cancelled(state)) {
                snprintf(request->error, sizeof(request->error),
                         "the window is closing");
                request->result = 0;
            } else {
                request->result = set_window_property(
                    state, request->path, request->value_type,
                    request->text_value, request->unit, request->error,
                    sizeof(request->error));
            }
            return request->result;
        }
        case ZSHARP_WM_GET_PROPERTY: {
            WindowReadRequest *request = (WindowReadRequest *)lparam;
            if (request == NULL) return 0;
            if (window_is_cancelled(state)) {
                snprintf(request->error, sizeof(request->error),
                         "the window is closing");
                request->result = 0;
            } else {
                request->result = runtime_get_window_property(
                    state, request->path, &request->value_type,
                    &request->text_value, request->error,
                    sizeof(request->error));
            }
            return request->result;
        }
        case WM_COMMAND: {
            HWND control_handle = (HWND)lparam;
            WindowControl *control = find_control(state, control_handle);
            if (control == NULL) break;
            if (HIWORD(wparam) == BN_CLICKED) {
                if (control->is_image_input) {
                    choose_image(state, control);
                } else if (control->is_package_input) {
                    choose_package(state, control);
                } else if (control->element->type == ZUI_BUTTON) {
                    activate_button(state, control);
                }
            } else if (HIWORD(wparam) == STN_CLICKED &&
                       control->element->type == ZUI_IMAGE) {
                run_callback(state, control->element, "left");
            } else if (control->element->type == ZUI_TEXT_INPUT) {
                if (HIWORD(wparam) == EN_SETFOCUS &&
                    control->is_multiline && control->placeholder_active) {
                    control->placeholder_active = 0;
                    SetWindowTextA(control->handle, "");
                } else if (HIWORD(wparam) == EN_KILLFOCUS &&
                           control->is_multiline &&
                           GetWindowTextLengthA(control->handle) == 0) {
                    ZSharpUIProperty *display = find_property(
                        control->element, "display");
                    if (display != NULL && display->text_value != NULL &&
                        display->text_value[0] != '\0') {
                        control->placeholder_active = 1;
                        SetWindowTextA(control->handle,
                                       display->text_value);
                    }
                } else if (HIWORD(wparam) == EN_CHANGE) {
                    update_input_contents(control);
                    update_multiline_scrollbar(control);
                }
            } else if (control->element->type == ZUI_DROPDOWN &&
                       HIWORD(wparam) == CBN_SELCHANGE) {
                ZSharpUIProperty *selected = find_property(
                    control->element, "selected");
                char *value = window_text_utf8(control->handle);
                if (selected != NULL && value != NULL) {
                    free(selected->text_value);
                    selected->text_value = value;
                    run_callback(state, control->element, "change");
                } else {
                    free(value);
                }
            }
            return 0;
        }
        case WM_CONTEXTMENU: {
            WindowControl *control = find_control(state, (HWND)wparam);
            if (control != NULL &&
                (control->element->type == ZUI_BUTTON ||
                 control->element->type == ZUI_IMAGE)) {
                run_callback(state, control->element, "right");
                return 0;
            }
            break;
        }
        case WM_CTLCOLORSTATIC: {
            WindowControl *control = find_control(state, (HWND)lparam);
            HDC context = (HDC)wparam;
            if (control != NULL && control->placeholder_active) {
                SetTextColor(context, RGB(128, 128, 128));
            } else if (control != NULL && control->has_text_color) {
                SetTextColor(context, control->text_color);
            }
            if (control != NULL && control->background != NULL) {
                ZSharpUIProperty *background = find_property(
                    control->element, "backgroundColor");
                SetBkMode(context, OPAQUE);
                SetBkColor(context, parse_color(
                    background == NULL ? NULL : background->text_value,
                    RGB(255, 255, 255)));
                return (LRESULT)control->background;
            }
            SetBkMode(context, TRANSPARENT);
            if (control != NULL && control->element->type == ZUI_TEXT)
                return (LRESULT)GetStockObject(HOLLOW_BRUSH);
            return (LRESULT)state->window_background;
        }
        case WM_CTLCOLOREDIT: {
            WindowControl *control = find_control(state, (HWND)lparam);
            HDC context = (HDC)wparam;
            if (control != NULL && control->placeholder_active) {
                SetTextColor(context, RGB(128, 128, 128));
            } else if (control != NULL && control->has_text_color) {
                SetTextColor(context, control->text_color);
            }
            if (control != NULL && control->background != NULL) {
                ZSharpUIProperty *background = find_property(
                    control->element, "backgroundColor");
                SetBkColor(context, parse_color(
                    background == NULL ? NULL : background->text_value,
                    RGB(255, 255, 255)));
                return (LRESULT)control->background;
            }
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_CTLCOLORLISTBOX: {
            WindowControl *control = find_dropdown_part(state, (HWND)lparam);
            HDC context = (HDC)wparam;
            if (control != NULL && control->has_text_color)
                SetTextColor(context, control->text_color);
            if (control != NULL && control->background != NULL) {
                ZSharpUIProperty *background = find_property(
                    control->element, "dropdownColor");
                SetBkColor(context, parse_color(
                    background == NULL ? NULL : background->text_value,
                    RGB(255, 255, 255)));
                return (LRESULT)control->background;
            }
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_DRAWITEM: {
            DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lparam;
            WindowControl *control = find_control(state, draw->hwndItem);
            if (control != NULL && control->element->type == ZUI_DROPDOWN) {
                WCHAR text[512] = {0};
                HGDIOBJ old = SelectObject(draw->hDC, control->font);
                RECT area = draw->rcItem;
                ZSharpUIProperty *options = find_property(control->element, "options");
                WCHAR *label = NULL;
                if (options && draw->itemID != (UINT)-1 && draw->itemID < options->item_count)
                    label = utf8_to_wide(options->items[draw->itemID]);
                else GetWindowTextW(control->handle, text, 512);
                FillRect(draw->hDC, &area, control->background ? control->background : state->window_background);
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, control->has_text_color ? control->text_color : RGB(228,233,230));
                area.left += 10; area.right -= 4;
                DrawTextW(draw->hDC, label ? label : text, -1, &area, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                free(label); SelectObject(draw->hDC, old); return TRUE;
            }
            if (control != NULL && control->element->type == ZUI_TEXT) {
                /* The window procedure can be re-entered. Keep the common
                 * label on a small stack buffer and grow only on demand. */
                WCHAR local[256] = {0};
                WCHAR *text = local;
                int capacity = (int)(sizeof(local) / sizeof(local[0]));
                int length = GetWindowTextLengthW(draw->hwndItem);
                if (length >= capacity) {
                    int needed = length >= 8192 ? 8192 : length + 1;
                    WCHAR *long_text = malloc((size_t)needed * sizeof(*long_text));
                    if (long_text != NULL) {
                        text = long_text;
                        capacity = needed;
                    }
                }
                HGDIOBJ previous_font;
                RECT text_area = draw->rcItem;
                if (!GetWindowTextW(draw->hwndItem, text, capacity)) text[0] = L'\0';
                paint_control_backdrop(control, draw);
                /* Composite ancestor panels over the window backdrop, in
                   parent-to-child order. Translate their full paint bounds so
                   gradients stay aligned rather than restarting at each label. */
                {
                    HWND parent = GetParent(control->handle);
                    size_t count = 0, i;
                    HWND *parents;
                    while (parent && parent != state->window) {
                        count++; parent = GetParent(parent);
                    }
                    parents = count ? (HWND *)malloc(count * sizeof(*parents)) : NULL;
                    parent = GetParent(control->handle);
                    for (i = 0; parents && i < count; i++) {
                        parents[i] = parent; parent = GetParent(parent);
                    }
                    while (parents && count) {
                        WindowControl *panel = find_control(state, parents[--count]);
                        ZSharpUIProperty *background = panel ? find_property(panel->element,"background") : NULL;
                        ZSharpPaint paint = {0}; char paint_error[128];
                        if (background && zsharp_paint_parse(background->text_value,&paint,paint_error,sizeof(paint_error))) {
                            RECT bounds; POINT origin = {0,0};
                            int saved = SaveDC(draw->hDC);
                            GetClientRect(panel->handle,&bounds);
                            MapWindowPoints(panel->handle,control->handle,&origin,1);
                            OffsetViewportOrgEx(draw->hDC,origin.x,origin.y,NULL);
                            paint_rectangle(draw->hDC,&bounds,&paint);
                            RestoreDC(draw->hDC,saved);
                            zsharp_paint_free(&paint);
                        }
                    }
                    free(parents);
                }
                {
                    ZSharpUIProperty *background = find_property(control->element,"backgroundColor");
                    ZSharpPaint paint;
                    char paint_error[128];
                    memset(&paint,0,sizeof(paint));
                    if (background != NULL && zsharp_paint_parse(background->text_value,&paint,paint_error,sizeof(paint_error))) {
                        paint_rectangle(draw->hDC,&draw->rcItem,&paint);
                        zsharp_paint_free(&paint);
                    }
                }
                previous_font = SelectObject(draw->hDC, control->font);
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, control->has_text_color
                    ? control->text_color : RGB(0, 0, 0));
                {
                    ZSharpUIProperty *alignment = find_property(
                        control->element, "textAlign");
                    UINT flags = DT_WORDBREAK | DT_NOPREFIX;
                    if (alignment != NULL && alignment->text_value != NULL &&
                        strcmp(alignment->text_value, "right") == 0)
                        flags |= DT_RIGHT;
                    else if (alignment != NULL && alignment->text_value != NULL &&
                             strcmp(alignment->text_value, "center") == 0)
                        flags |= DT_CENTER;
                    else
                        flags |= DT_LEFT;
                    DrawTextW(draw->hDC, text, -1, &text_area, flags);
                }
                if (text != local) free(text);
                SelectObject(draw->hDC, previous_font);
                return TRUE;
            }
            if (control != NULL && control->element->type == ZUI_BUTTON) {
                WCHAR text[512];
                char paint_error[128] = {0};
                HGDIOBJ previous_font;
                ZSharpUIProperty *hover_background = control->hovered
                    ? find_property(control->element, "hoverButtonColor")
                    : GetFocus() == control->handle ? find_property(control->element,"focusButtonColor") : NULL;
                ZSharpUIProperty *hover_text = control->hovered
                    ? find_property(control->element, "hoverTextColor")
                    : GetFocus() == control->handle ? find_property(control->element,"focusTextColor") : NULL;
                ZSharpUIProperty *border_width = find_property(
                    control->element, "borderWidth");
                ZSharpUIProperty *border_color = control->hovered &&
                    find_property(control->element, "hoverBorderColor") != NULL
                        ? find_property(control->element, "hoverBorderColor")
                        : GetFocus() == control->handle && find_property(control->element,"focusBorderColor") != NULL
                            ? find_property(control->element,"focusBorderColor") : find_property(control->element, "borderColor");
                ZSharpUIProperty *border_radius = find_property(
                    control->element, "borderRadius");
                ZSharpPaint hover_paint;
                ZSharpPaint transition_paint;
                uint32_t transition_rgb;
                unsigned char transition_alpha;
                const ZSharpPaint *active_paint = &control->button_paint;
                int has_hover_paint = 0;
                int radius = measurement_pixels(border_radius,
                                                state->scale, 0);
                int stroke = measurement_pixels(border_width,
                                                state->scale, 0);
                COLORREF color = control->has_button_color
                    ? control->button_color : RGB(240, 240, 240);
                memset(&hover_paint, 0, sizeof(hover_paint));
                paint_control_backdrop(control, draw);
                if (hover_background != NULL &&
                    zsharp_paint_parse(hover_background->text_value,
                                       &hover_paint, paint_error,
                                       sizeof(paint_error))) {
                    active_paint = &hover_paint;
                    has_hover_paint = 1;
                    color = paint_first_color(active_paint, color);
                }
                {
                    ZSharpUIProperty *transition=find_property(control->element,"transition");
                    double duration=0;int easing=0;
                    if(transition && zsharp_style_transition_parse(transition->text_value,&duration,&easing) &&
                        active_paint->kind==ZSHARP_PAINT_SOLID && active_paint->color_count>0) {
                        double target[6]={0}, output[6];
                        ZSharpUIProperty *opacity=find_property(control->element,control->hovered ? "hoverOpacity" :
                            GetFocus()==control->handle ? "focusOpacity" : "opacity");
                        if(opacity==NULL)opacity=find_property(control->element,"opacity");
                        target[0]=(active_paint->colors[0]>>16)&255;
                        target[1]=(active_paint->colors[0]>>8)&255;target[2]=active_paint->colors[0]&255;
                        target[3]=zsharp_paint_alpha_sample(active_paint,0);
                        target[4]=opacity ? strtod(opacity->text_value,NULL) : 1;
                        double now = GetTickCount64() / 1000.0;
                        zsharp_style_tween(&control->background_tween,target,now,duration,easing,output);
                        schedule_transition(control, &control->background_tween, now, duration);
                        transition_rgb=((uint32_t)(output[0]+.5)<<16)|((uint32_t)(output[1]+.5)<<8)|(uint32_t)(output[2]+.5);
                        transition_alpha=(unsigned char)(output[3]+.5);
                        memset(&transition_paint,0,sizeof(transition_paint));
                        transition_paint.colors=&transition_rgb;transition_paint.alphas=&transition_alpha;transition_paint.color_count=1;
                        active_paint=&transition_paint;color=paint_first_color(active_paint,color);
                        if(output[4]<1 || (GetWindowLongPtrA(control->handle,GWL_EXSTYLE)&WS_EX_LAYERED)) {
                            SetWindowLongPtrA(control->handle,GWL_EXSTYLE,GetWindowLongPtrA(control->handle,GWL_EXSTYLE)|WS_EX_LAYERED);
                            SetLayeredWindowAttributes(control->handle,0,(BYTE)(output[4]*255+.5),LWA_ALPHA);
                        }
                    }
                }
                if (active_paint->color_count != 0 && radius > 0 &&
                    zsharp_paint_alpha_sample(active_paint, 0) == 255 &&
                    active_paint->kind == ZSHARP_PAINT_SOLID) {
                    HBRUSH brush = CreateSolidBrush(color);
                    HGDIOBJ old_brush = SelectObject(draw->hDC, brush);
                    HGDIOBJ old_pen = SelectObject(
                        draw->hDC, GetStockObject(NULL_PEN));
                    RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                              draw->rcItem.right, draw->rcItem.bottom,
                              radius * 2, radius * 2);
                    SelectObject(draw->hDC, old_pen);
                    SelectObject(draw->hDC, old_brush);
                    DeleteObject(brush);
                } else if (active_paint->color_count != 0) {
                    paint_rectangle(draw->hDC, &draw->rcItem, active_paint);
                } else {
                    HBRUSH brush = CreateSolidBrush(color);
                    FillRect(draw->hDC, &draw->rcItem, brush);
                    DeleteObject(brush);
                }
                if (stroke > 0 && border_color != NULL) {
                    COLORREF line = parse_color(border_color->text_value,
                                                RGB(128, 128, 128));
                    HPEN pen = CreatePen(PS_SOLID, stroke, line);
                    HGDIOBJ old_pen = SelectObject(draw->hDC, pen);
                    HGDIOBJ old_brush = SelectObject(
                        draw->hDC, GetStockObject(NULL_BRUSH));
                    RoundRect(draw->hDC, draw->rcItem.left,
                              draw->rcItem.top, draw->rcItem.right,
                              draw->rcItem.bottom,
                              radius > 0 ? radius * 2 : 1,
                              radius > 0 ? radius * 2 : 1);
                    SelectObject(draw->hDC, old_brush);
                    SelectObject(draw->hDC, old_pen);
                    DeleteObject(pen);
                } else if (border_width == NULL) {
                    DrawEdge(draw->hDC, &draw->rcItem,
                             (draw->itemState & ODS_SELECTED) ? EDGE_SUNKEN
                                                              : EDGE_RAISED,
                             BF_RECT);
                }
                GetWindowTextW(draw->hwndItem, text,
                               (int)(sizeof(text) / sizeof(text[0])));
                previous_font = SelectObject(draw->hDC, control->font);
                SetBkMode(draw->hDC, TRANSPARENT);
                {
                    COLORREF foreground=hover_text != NULL ? parse_color(hover_text->text_value,control->text_color) :
                        control->has_text_color ? control->text_color : RGB(0,0,0);
                    ZSharpUIProperty *transition=find_property(control->element,"transition");
                    double duration;int easing;
                    if(transition && zsharp_style_transition_parse(transition->text_value,&duration,&easing)) {
                        double target[6]={GetRValue(foreground),GetGValue(foreground),GetBValue(foreground),0,0,0}, output[6];
                        double now = GetTickCount64() / 1000.0;
                        zsharp_style_tween(&control->text_tween,target,now,duration,easing,output);
                        schedule_transition(control, &control->text_tween, now, duration);
                        foreground=RGB((BYTE)(output[0]+.5),(BYTE)(output[1]+.5),(BYTE)(output[2]+.5));
                    }
                    SetTextColor(draw->hDC,foreground);
                }
                DrawTextW(draw->hDC, text, -1, &draw->rcItem,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(draw->hDC, previous_font);
                if (has_hover_paint) zsharp_paint_free(&hover_paint);
                return TRUE;
            }
            break;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint;
            RECT area;
            HDC target = BeginPaint(window, &paint);
            if (background_is_opaque_solid(state))
                FillRect(target, &paint.rcPaint, state->window_background);
            else {
                GetClientRect(window, &area);
                paint_window_background(state, target, &area);
            }
            EndPaint(window, &paint);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            caption_hover(state, NULL);
            if (wparam == SIZE_MINIMIZED) release_window_images(state);
            else if (state->control_count != 0) layout_controls(state);
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO info;
            int position;
            memset(&info, 0, sizeof(info));
            info.cbSize = sizeof(info);
            info.fMask = SIF_ALL;
            GetScrollInfo(window, SB_VERT, &info);
            position = state->scroll_y;
            switch (LOWORD(wparam)) {
                case SB_TOP: position = 0; break;
                case SB_BOTTOM: position = info.nMax; break;
                case SB_LINEUP: position -= 32; break;
                case SB_LINEDOWN: position += 32; break;
                case SB_PAGEUP: position -= (int)info.nPage; break;
                case SB_PAGEDOWN: position += (int)info.nPage; break;
                case SB_THUMBPOSITION:
                case SB_THUMBTRACK: position = info.nTrackPos; break;
                default: return 0;
            }
            set_vertical_scroll(state, position);
            return 0;
        }
        case WM_MOUSEWHEEL:
            set_vertical_scroll(
                state, state->scroll_y -
                GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA * 48);
            return 0;
        case WM_CLOSE:
            InterlockedExchange(&state->closing, 1);
            DestroyWindow(window);
            return 0;
        case WM_TIMER:
            if(wparam==2) {
                paint_active_transitions(state);
                return 0;
            }
            if (wparam == 1) {
                KillTimer(window, 1);
                DestroyWindow(window);
                return 0;
            }
            break;
        case WM_DESTROY:
            InterlockedExchange(&state->closing, 1);
            if (state->group->text_pending == window) flush_group_text(state->group);
            remove_window_tray(state);
            release_window_images(state);
            if (state->counted) {
                state->counted = 0;
                if (--state->group->live == 0 && state->group->pumping) PostQuitMessage(0);
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

static int text_height(const char *variant) {
    if (variant == NULL || strcmp(variant, "paragraph") == 0) return 20;
    if (strcmp(variant, "subheader") == 0) return 28;
    if (strcmp(variant, "header") == 0) return 36;
    if (strcmp(variant, "subtitle") == 0) return 44;
    return 52;
}

static HFONT create_element_font(const ZSharpUIElement *element,
                                 double scale, int *owned) {
    ZSharpUIProperty *size = find_property((ZSharpUIElement *)element,
                                           "fontSize");
    ZSharpUIProperty *family = find_property((ZSharpUIElement *)element,
                                             "fontFamily");
    ZSharpUIProperty *weight = find_property((ZSharpUIElement *)element,
                                             "fontWeight");
    int fallback = element->type == ZUI_TEXT
        ? text_height(element->variant) : 14;
    int height;
    int font_weight;
    const char *face;
    if (element->type != ZUI_TEXT && size == NULL && family == NULL &&
        weight == NULL && fabs(scale - 1.0) < 0.01) {
        *owned = 0;
        return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
    height = -measurement_pixels(size, scale, fallback);
    if (height == 0) height = -fallback;
    font_weight = weight != NULL && weight->text_value != NULL
        ? (strcmp(weight->text_value, "bold") == 0 ? FW_BOLD : FW_NORMAL)
        : element->type == ZUI_TEXT && element->variant != NULL &&
          (strcmp(element->variant, "title") == 0 ||
           strcmp(element->variant, "header") == 0)
              ? FW_BOLD : FW_NORMAL;
    face = family != NULL && family->text_value != NULL
        ? family->text_value : "Segoe UI";
    *owned = 1;
    return CreateFontA(height, 0, 0, 0, font_weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

static void element_default_size(const ZSharpUIElement *element,
                                 int *width, int *height) {
    *width = 200;
    *height = 32;
    if (element->type == ZUI_TEXT) {
        *width = 400;
        *height = text_height(element->variant) + 12;
    }
}

static int wrapped_text_height(WindowState *state, WindowControl *control,
                               int width, int fallback) {
    HDC context;
    HGDIOBJ previous;
    RECT bounds = {0, 0, width > 16 ? width - 16 : width, 0};
    WCHAR local[256];
    WCHAR *text = local;
    int length;
    int height = fallback;
    if (width <= 0 || control->handle == NULL) return fallback;
    if (width == control->wrap_width && fallback == control->wrap_min_height)
        return control->wrap_height;
    length = GetWindowTextLengthW(control->handle);
    if (length >= (int)ARRAYSIZE(local)) {
        text = malloc(((size_t)length + 1) * sizeof(WCHAR));
        if (text == NULL) return fallback;
    }
    if (!GetWindowTextW(control->handle, text, length + 1)) text[0] = L'\0';
    context = GetDC(state->window);
    if (context != NULL) {
        previous = SelectObject(context, control->font);
        if (DrawTextW(context, text, -1, &bounds,
                      DT_CALCRECT | DT_WORDBREAK |
                      DT_NOPREFIX) != 0) {
            height = bounds.bottom - bounds.top + 6;
            if (height < fallback) height = fallback;
        }
        SelectObject(context, previous);
        ReleaseDC(state->window, context);
        control->wrap_width = width;
        control->wrap_min_height = fallback;
        control->wrap_height = height;
    }
    if (text != local) free(text);
    return height;
}

static int longest_word_width(WindowState *state, WindowControl *control) {
    HDC context;
    HGDIOBJ previous;
    char *text;
    char *cursor;
    int length;
    int longest = 0;
    if (control->handle == NULL) return 0;
    length = GetWindowTextLengthA(control->handle);
    text = (char *)malloc((size_t)length + 1);
    if (text == NULL) return 0;
    GetWindowTextA(control->handle, text, length + 1);
    context = GetDC(state->window);
    if (context != NULL) {
        previous = SelectObject(context, control->font);
        cursor = text;
        while (*cursor != '\0') {
            char *start;
            SIZE size;
            while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' ||
                   *cursor == '\n') cursor++;
            start = cursor;
            while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t' &&
                   *cursor != '\r' && *cursor != '\n') cursor++;
            if (cursor > start && GetTextExtentPoint32A(
                    context, start, (int)(cursor - start), &size) &&
                size.cx > longest) longest = size.cx;
        }
        SelectObject(context, previous);
        ReleaseDC(state->window, context);
    }
    free(text);
    return longest;
}

static void set_control_image(WindowControl *control, HBITMAP bitmap,
                              int width, int height) {
    HBITMAP previous = control->bitmap;
    HBITMAP displayed = control->displayed_bitmap;
    control->bitmap = bitmap;
    control->bitmap_width = width;
    control->bitmap_height = height;
    control->displayed_bitmap = NULL;
    if (IsWindow(control->handle)) {
        SendMessageA(control->handle, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)bitmap);
        control->displayed_bitmap = (HBITMAP)SendMessageA(
            control->handle, STM_GETIMAGE, IMAGE_BITMAP, 0);
    }
    /* Windows can retain its own copy when the bitmap has an alpha channel. */
    if (displayed != NULL && displayed != previous && displayed != control->displayed_bitmap)
        DeleteObject(displayed);
    if (previous != NULL && previous != control->displayed_bitmap) DeleteObject(previous);
}

static void release_control_image(WindowControl *control) {
    if (control->bitmap != NULL) set_control_image(control, NULL, 0, 0);
}

static void release_window_images(WindowState *state) {
    size_t i;
    for (i = 0; i < state->control_count; i++)
        release_control_image(&state->controls[i]);
}

static int control_image_needed(const WindowControl *control) {
    const WindowState *state = control->state;
    RECT bounds;
    HWND parent;
    if (state->panel->after_tray || IsIconic(state->window) ||
        !(GetWindowLongPtrA(control->handle, GWL_STYLE) & WS_VISIBLE)) return 0;
    bounds = control_bounds(control->handle, NULL);
    for (parent = GetParent(control->handle); parent != NULL; parent = GetParent(parent)) {
        RECT client;
        if (parent != state->window &&
            !(GetWindowLongPtrA(parent, GWL_STYLE) & WS_VISIBLE)) return 0;
        GetClientRect(parent, &client);
        MapWindowPoints(parent, NULL, (POINT *)&client, 2);
        if (!IntersectRect(&bounds, &bounds, &client)) return 0;
        if (parent == state->window) break;
    }
    return 1;
}

static void reload_control_image(WindowState *state, WindowControl *control,
                                 int width, int height) {
    ZSharpUIProperty *file;
    char *image_path;
    HBITMAP replacement;
    if (control->element->type != ZUI_IMAGE) return;
    if (width <= 0 || height <= 0 || !control_image_needed(control)) {
        release_control_image(control);
        return;
    }
    if (control->bitmap != NULL && control->bitmap_width == width &&
        control->bitmap_height == height) return;
    file = find_property(control->element, "file");
    if (file == NULL || file->text_value == NULL) return;
    image_path = join_path(state->project_root, file->text_value);
    replacement = image_path == NULL ? NULL :
        load_image_bitmap(image_path, width, height);
    free(image_path);
    if (replacement == NULL) return;
    set_control_image(control, replacement, width, height);
}

static void layout_controls(WindowState *state) {
    RECT area;
    ZSharpWindow *window = &state->program->window;
    ZSharpLayoutRect *rects = (ZSharpLayoutRect *)calloc(window->element_count, sizeof(*rects));
    size_t index;
    int client_width;
    int client_height;
    int content_bottom = 0;
    int initial_scroll = state->scroll_y;
    int needs_scroll;
    int origin_x;
    int origin_y;
    double responsive_scale;
    SCROLLINFO scroll;
    if (rects == NULL) return;
    GetClientRect(state->window, &area);
    client_width = area.right - area.left;
    client_height = area.bottom - area.top;
    responsive_scale = state->layout_width > 0
        ? (double)client_width / (double)state->layout_width : 1.0;
    if (state->layout_height > 0) {
        double height_scale = (double)client_height /
                              (double)state->layout_height;
        if (height_scale < responsive_scale) responsive_scale = height_scale;
    }
    if (responsive_scale < 0.05) responsive_scale = 0.05;
    /* Managed layouts grow available space, not logical pixels or fonts. */
    for (index = 0; index < window->element_count; index++) {
        if (window->elements[index].type == ZUI_CONTAINER) {
            responsive_scale = 1.0;
            break;
        }
    }
    origin_x = (int)((client_width - state->layout_width * responsive_scale) /
                     2.0 + 0.5);
    origin_y = (int)((client_height - state->layout_height * responsive_scale) /
                     2.0 + 0.5);
    if (fabs(state->rendered_scale - responsive_scale) > 0.01) {
        for (index = 0; index < state->control_count; index++) {
            WindowControl *control = &state->controls[index];
            int owns_font = 0;
            HFONT font = create_element_font(control->element,
                state->scale * responsive_scale, &owns_font);
            if (font != NULL) {
                SendMessageA(control->handle, WM_SETFONT, (WPARAM)font, FALSE);
                if (control->owns_font) DeleteObject(control->font);
                control->font = font;
                control->owns_font = owns_font;
                control->wrap_width = 0;
                InvalidateRect(control->handle, NULL, FALSE);
            }
        }
        state->rendered_scale = responsive_scale;
    }
    for (index = 0; index < state->control_count; index++) {
        WindowControl *control = &state->controls[index];
        ZSharpUIElement *element = control->element;
        int default_width;
        int default_height;
        int width;
        int height;
        int x;
        int y;
        int offset_x;
        int offset_y;
        ZSharpUIProperty *anchor_x;
        ZSharpUIProperty *anchor_y;
        element_default_size(element, &default_width, &default_height);
        width = (int)((double)measurement_pixels(
            find_property(element, "width"), state->scale, default_width) *
            responsive_scale + 0.5);
        height = (int)((double)measurement_pixels(
            find_property(element, "height"), state->scale, default_height) *
            responsive_scale + 0.5);
        offset_x = (int)((double)measurement_pixels(
            find_property(element, "locationX"), state->scale, 0) *
            responsive_scale + 0.5);
        offset_y = (int)((double)measurement_pixels(
            find_property(element, "locationY"), state->scale, 0) *
            responsive_scale + 0.5);
        anchor_x = find_property(element, "anchorX");
        anchor_y = find_property(element, "anchorY");
        x = origin_x + (int)(((double)state->layout_width / 2.0 +
            (double)measurement_pixels(find_property(element, "locationX"),
                                       state->scale, 0) -
            (double)measurement_pixels(find_property(element, "width"),
                                       state->scale, default_width) / 2.0) *
            responsive_scale + 0.5);
        if (anchor_x != NULL && strcmp(anchor_x->text_value, "left") == 0)
            x = offset_x;
        else if (anchor_x != NULL &&
                 strcmp(anchor_x->text_value, "right") == 0)
            x = client_width - width - offset_x;
        if (element->type != ZUI_TEXT) {
            if (width < 32) width = 32;
            if (height < 16) height = 16;
        } else {
            int available_width = client_width - x - 8;
            if (width < 24) width = 24;
            if (available_width < 1) available_width = 1;
            if (width > available_width) width = available_width;
            if (width < 1) width = 1;
            height = wrapped_text_height(state, control, width, height);
        }
        y = origin_y + (int)(((double)state->layout_height / 2.0 -
            (double)measurement_pixels(find_property(element, "locationY"),
                                       state->scale, 0) -
            (double)measurement_pixels(find_property(element, "height"),
                                       state->scale, default_height) / 2.0) *
            responsive_scale + 0.5);
        if (anchor_y != NULL && strcmp(anchor_y->text_value, "top") == 0)
            y = offset_y;
        else if (anchor_y != NULL &&
                 strcmp(anchor_y->text_value, "bottom") == 0)
            y = client_height - height - offset_y;
        rects[element - window->elements].x = x;
        rects[element - window->elements].y = y;
        rects[element - window->elements].width = width;
        rects[element - window->elements].height = height;
    }
    zsharp_window_layout(window, client_width, client_height, state->scale, rects);
    for (index = 0; index < state->control_count; index++) {
        WindowControl *control = &state->controls[index];
        ZSharpLayoutRect *r = &rects[control->element - window->elements];
        ZSharpUIProperty *opacity = find_property(control->element, "opacity");
        double alpha = opacity == NULL ? 1 : strtod(opacity->text_value, NULL);
        int width = (int)r->width, height = (int)r->height;
        size_t parent = zsharp_window_parent(control->element);
        HWND parent_window = GetParent(control->handle);
        RECT old_bounds, new_bounds;
        int moved, previously_visible;
        int x = (int)r->x, y = (int)r->y;
        if (parent) { x -= (int)rects[parent - 1].x; y -= (int)rects[parent - 1].y; }
        else y -= state->scroll_y;
        if (width < 1) width = 1;
        if (height < 1) height = 1;
        SetRect(&new_bounds, x, y, x + width, y + height);
        previously_visible = (GetWindowLongPtrA(control->handle, GWL_STYLE) & WS_VISIBLE) != 0;
        moved = !control->layout_initialized || !EqualRect(&new_bounds, &control->layout_bounds);
        if (previously_visible && (moved || r->hidden))
            old_bounds = control_bounds(control->handle, parent_window);
        if (previously_visible && r->hidden) ShowWindow(control->handle, SW_HIDE);
        if (!parent && !r->hidden && r->y + r->height > content_bottom) content_bottom = (int)(r->y + r->height);
        if (!control->layout_initialized && alpha < 1) {
            SetWindowLongPtrA(control->handle, GWL_EXSTYLE,
                GetWindowLongPtrA(control->handle, GWL_EXSTYLE) | WS_EX_LAYERED);
            SetLayeredWindowAttributes(control->handle, 0, (BYTE)(alpha * 255 + 0.5), LWA_ALPHA);
        }
        if (moved) {
            SetWindowPos(control->handle, NULL, x, y, width,
                         control->element->type == ZUI_DROPDOWN ? height + 240 : height,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            control->layout_bounds = new_bounds;
            control->layout_initialized = 1;
        }
        if (!previously_visible && !r->hidden) ShowWindow(control->handle, SW_SHOWNA);
        if (control->element->type == ZUI_CONTAINER) {
            int axis, radius = measurement_pixels(find_property(control->element,"borderRadius"),state->scale,0);
            control->scroll_x = (int)r->scroll_x; control->scroll_y = (int)r->scroll_y;
            control->content_width = (int)r->content_width; control->content_height = (int)r->content_height;
            for (axis=0;axis<2;axis++) {
                int enabled = panel_scroll_enabled(control->element,!axis);
                SCROLLINFO info = {0}; info.cbSize=sizeof(info); info.fMask=SIF_RANGE | SIF_PAGE | SIF_POS;
                info.nMax = (axis ? control->content_height : control->content_width)-1;
                info.nPage = (UINT)(axis ? height : width);
                info.nPos = axis ? control->scroll_y : control->scroll_x;
                SetScrollInfo(control->handle,axis ? SB_VERT : SB_HORZ,&info,TRUE);
                ShowScrollBar(control->handle,axis ? SB_VERT : SB_HORZ,enabled && info.nMax >= (int)info.nPage);
            }
            if (moved && radius > 0) {
                HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2);
                if (region != NULL && !SetWindowRgn(control->handle, region, FALSE)) DeleteObject(region);
            }
        }
        if (moved) update_multiline_scrollbar(control);
        if (moved && control->element->type == ZUI_DROPDOWN) {
            int radius = measurement_pixels(find_property(control->element,"borderRadius"),state->scale,0);
            SendMessageW(control->handle, CB_SETITEMHEIGHT, (WPARAM)-1, height > 6 ? height - 6 : 1);
            SendMessageW(control->handle, CB_SETITEMHEIGHT, 0, height > 6 ? height - 6 : 1);
            if (radius > 0) {
                HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2);
                if (region != NULL && !SetWindowRgn(control->handle, region, FALSE)) DeleteObject(region);
            }
        }
        if (previously_visible && (moved || r->hidden)) invalidate_bounds(parent_window, old_bounds);
        if (!r->hidden && (moved || !previously_visible))
            invalidate_bounds(parent_window, control_bounds(control->handle, parent_window));
        reload_control_image(state, control, width, height);
    }
    free(rects);
    state->content_height = content_bottom > client_height
        ? content_bottom + (int)(16.0 * responsive_scale + 0.5)
        : client_height;
    needs_scroll = state->content_height > client_height;
    if (needs_scroll != state->vertical_scroll_visible) {
        state->vertical_scroll_visible = needs_scroll;
        ShowScrollBar(state->window, SB_VERT, needs_scroll);
        layout_controls(state);
        return;
    }
    if (state->scroll_y > state->content_height - client_height)
        state->scroll_y = state->content_height - client_height;
    if (state->scroll_y < 0) state->scroll_y = 0;
    memset(&scroll, 0, sizeof(scroll));
    scroll.cbSize = sizeof(scroll);
    scroll.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    scroll.nMin = 0;
    scroll.nMax = state->content_height > 0 ? state->content_height - 1 : 0;
    scroll.nPage = (UINT)(client_height > 0 ? client_height : 0);
    scroll.nPos = state->scroll_y;
    SetScrollInfo(state->window, SB_VERT, &scroll, TRUE);
    if (initial_scroll != state->scroll_y) {
        layout_controls(state);
        return;
    }
}

static LRESULT CALLBACK dropdown_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    WindowControl *control = (WindowControl *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!control || !control->native_proc) return DefWindowProcW(window,message,wparam,lparam);
    if (message == WM_NCHITTEST && child_passes_hit(control, lparam)) return HTTRANSPARENT;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT area;
        WCHAR text[512] = {0};
        HDC dc = BeginPaint(window, &ps);
        HGDIOBJ old;
        HPEN pen;
        HGDIOBJ old_pen;
        GetClientRect(window, &area);
        {
            int radius = measurement_pixels(find_property(control->element,"borderRadius"),control->state->scale,0);
            HGDIOBJ old_brush, old_outline;
            FillRect(dc, &area, control->state->window_background);
            old_brush = SelectObject(dc,control->background ? control->background : control->state->window_background);
            old_outline = SelectObject(dc,GetStockObject(NULL_PEN));
            RoundRect(dc,area.left,area.top,area.right,area.bottom,radius*2,radius*2);
            SelectObject(dc,old_outline); SelectObject(dc,old_brush);
        }
        GetWindowTextW(window, text, 512);
        old = SelectObject(dc, control->font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, control->has_text_color ? control->text_color : RGB(228,233,230));
        area.left += 10; area.right -= 28;
        DrawTextW(dc,text,-1,&area,DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        area.left = area.right + 8;
        pen = CreatePen(PS_SOLID, 1, RGB(145,163,152));
        old_pen = SelectObject(dc,pen);
        MoveToEx(dc,area.left,area.bottom/2-2,NULL);
        LineTo(dc,area.left+4,area.bottom/2+2);
        LineTo(dc,area.left+8,area.bottom/2-2);
        SelectObject(dc,old_pen); DeleteObject(pen);
        SelectObject(dc,old); EndPaint(window,&ps); return 0;
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_NCPAINT) return 0;
    return CallWindowProcW(control->native_proc,window,message,wparam,lparam);
}

static int panel_scroll_enabled(ZSharpUIElement *element, int horizontal) {
    ZSharpUIProperty *p = find_property(element, horizontal ? "overflowX" : "overflowY");
    if (!p) p = find_property(element,"overflow");
    return p && (!strcmp(p->text_value,"auto") || !strcmp(p->text_value,"scroll"));
}

static LRESULT CALLBACK container_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    WindowControl *control = (WindowControl *)GetWindowLongPtrA(window,GWLP_USERDATA);
    WindowState *state = control ? control->state : NULL;
    if (!state) return DefWindowProcA(window,message,wparam,lparam);
    if (message == WM_NCHITTEST && child_passes_hit(control, lparam)) return HTTRANSPARENT;
    switch (message) {
        case WM_COMMAND: case WM_NOTIFY: case WM_DRAWITEM:
        case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: case WM_CTLCOLORLISTBOX:
            return SendMessageA(state->window,message,wparam,lparam);
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps; RECT bounds; ZSharpPaint paint = {0}; char error[128];
            ZSharpUIProperty *background = find_property(control->element,"background");
            HDC dc = BeginPaint(window,&ps); GetClientRect(window,&bounds);
            if (background && zsharp_paint_parse(background->text_value,&paint,error,sizeof(error))) {
                paint_rectangle(dc,&bounds,&paint); zsharp_paint_free(&paint);
            } else FillRect(dc,&bounds,state->window_background);
            { ZSharpUIProperty *border = find_property(control->element,"borderColor");
              int width = measurement_pixels(find_property(control->element,"borderWidth"),state->scale,0);
              if (border && width > 0) {
                  HBRUSH brush = CreateSolidBrush(parse_color(border->text_value,RGB(0,0,0)));
                  int b; for (b=0;b<width;b++) { FrameRect(dc,&bounds,brush); InflateRect(&bounds,-1,-1); }
                  DeleteObject(brush);
              } }
            EndPaint(window,&ps); return 0;
        }
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_VSCROLL: case WM_HSCROLL: {
            int horizontal = message == WM_HSCROLL || message == WM_MOUSEHWHEEL;
            int position = horizontal ? control->scroll_x : control->scroll_y;
            SCROLLINFO info = {0}; char path[512], number[64], error[128];
            if (!panel_scroll_enabled(control->element,horizontal))
                return SendMessageA(GetParent(window),message,wparam,lparam);
            info.cbSize=sizeof(info); info.fMask=SIF_ALL;
            GetScrollInfo(window,horizontal ? SB_HORZ : SB_VERT,&info);
            if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL)
                position += (horizontal ? 1 : -1) * (int)((short)HIWORD(wparam)) * 48 / WHEEL_DELTA;
            else switch (LOWORD(wparam)) {
                case SB_TOP: position=0; break;
                case SB_BOTTOM: position=info.nMax; break;
                case SB_LINEUP: position-=24; break;
                case SB_LINEDOWN: position+=24; break;
                case SB_PAGEUP: position-=(int)info.nPage; break;
                case SB_PAGEDOWN: position+=(int)info.nPage; break;
                case SB_THUMBPOSITION: case SB_THUMBTRACK: position=info.nTrackPos; break;
                default: return 0;
            }
            if (position<0) position=0;
            snprintf(path,sizeof(path),"%s.scrollTo",control->element->name);
            zsharp_window_model_set(state->program,path,ZWINDOW_VALUE_IDENTIFIER,"none",ZUI_UNIT_NONE,NULL,NULL,error,sizeof(error));
            snprintf(path,sizeof(path),"%s.%s",control->element->name,horizontal ? "scrollLeft" : "scrollTop");
            snprintf(number,sizeof(number),"%.6f",position/state->scale);
            zsharp_window_model_set(state->program,path,ZWINDOW_VALUE_MEASUREMENT,number,ZUI_UNIT_PX,NULL,NULL,error,sizeof(error));
            layout_controls(state); return 0;
        }
    }
    return DefWindowProcA(window,message,wparam,lparam);
}

static int create_controls(WindowState *state, int client_width,
                           int client_height, double scale, char *error,
                           size_t error_size) {
    ZSharpWindow *window = &state->program->window;
    size_t index;
    size_t control_index = 0;
    state->controls = (WindowControl *)calloc(
        window->element_count, sizeof(*state->controls));
    if (state->controls == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (index = 0; index < window->element_count; index++) {
        ZSharpUIElement *element = &window->elements[index];
        ZSharpUIProperty *x_property;
        ZSharpUIProperty *y_property;
        ZSharpUIProperty *width_property;
        ZSharpUIProperty *height_property;
        ZSharpUIProperty *text_property = NULL;
        ZSharpUIProperty *color_property = NULL;
        WindowControl *control;
        const char *class_name;
        const char *display_text = "";
        DWORD style = WS_CHILD | WS_VISIBLE;
        int default_width;
        int default_height;
        int x;
        int y;
        int width;
        int height;
        if (element->type == ZUI_DESIGN) continue;
        element_default_size(element, &default_width, &default_height);
        if (element->type == ZUI_CONTAINER) {
            class_name = "STATIC";
            style |= WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        } else if (element->type == ZUI_TEXT) {
            class_name = "STATIC";
            text_property = find_property(element, "content");
            color_property = find_property(element, "color");
            display_text = text_property == NULL ? "" : text_property->text_value;
            style |= SS_OWNERDRAW;
        } else if (element->type == ZUI_BUTTON) {
            class_name = "BUTTON";
            text_property = find_property(element, "text");
            color_property = find_property(element, "textColor");
            display_text = text_property == NULL ? "" : text_property->text_value;
            style |= BS_OWNERDRAW;
        } else if (element->type == ZUI_IMAGE) {
            class_name = "STATIC";
            display_text = "";
            style |= SS_BITMAP | SS_CENTERIMAGE;
            if (find_property(element, "left") != NULL)
                style |= SS_NOTIFY;
        } else if (element->type == ZUI_DROPDOWN) {
            ZSharpUIProperty *selected = find_property(element, "selected");
            class_name = "COMBOBOX";
            display_text = selected == NULL ? "" : selected->text_value;
            color_property = find_property(element, "textColor");
            style |= CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL |
                     WS_TABSTOP;
            style |= CBS_OWNERDRAWFIXED;
        } else {
            ZSharpUIProperty *type = find_property(element, "type");
            ZSharpUIProperty *display = find_property(element, "display");
            ZSharpUIProperty *alignment = find_property(element, "textAlign");
            ZSharpUIProperty *transform = find_property(element, "textTransform");
            int is_image = type != NULL &&
                           strcmp(type->text_value, "image") == 0;
            int is_package = type != NULL &&
                             strcmp(type->text_value, "package") == 0;
            int is_multiline = !is_image && !is_package &&
                status_property(element, "multiline", 0);
            int wraps = status_property(element, "wrap", 1);
            color_property = find_property(element, "textColor");
            class_name = (is_image || is_package) ? "BUTTON" : "EDIT";
            display_text = (is_image || is_package || is_multiline) &&
                display != NULL
                ? display->text_value : "";
            if (is_image || is_package) {
                style |= BS_PUSHBUTTON;
            } else if (is_multiline) {
                style |= WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL |
                         ES_WANTRETURN | WS_VSCROLL;
                if (!wraps) style |= ES_AUTOHSCROLL | WS_HSCROLL;
            } else {
                style |= WS_BORDER | ES_AUTOHSCROLL;
            }
            if (!is_image && !is_package && alignment != NULL) {
                if (strcmp(alignment->text_value, "center") == 0)
                    style |= ES_CENTER;
                else if (strcmp(alignment->text_value, "right") == 0)
                    style |= ES_RIGHT;
                else
                    style |= ES_LEFT;
            }
            if (!is_image && !is_package && transform != NULL) {
                if (strcmp(transform->text_value, "uppercase") == 0)
                    style |= ES_UPPERCASE;
                else if (strcmp(transform->text_value, "lowercase") == 0)
                    style |= ES_LOWERCASE;
            }
        }
        x_property = find_property(element, "locationX");
        y_property = find_property(element, "locationY");
        width_property = find_property(element, "width");
        height_property = find_property(element, "height");
        width = measurement_pixels(width_property, scale, default_width);
        height = measurement_pixels(height_property, scale, default_height);
        x = client_width / 2 + measurement_pixels(x_property, scale, 0) -
            width / 2;
        y = client_height / 2 - measurement_pixels(y_property, scale, 0) -
            height / 2;
        control = &state->controls[control_index];
        control->element = element;
        control->state = state;
        control->draggable = zsharp_window_draggable(window, element);
        ZSharpUIProperty *role = find_property(element, "windowControl");
        control->snap_button = element->type == ZUI_BUTTON && role && role->text_value &&
            (!strcmp(role->text_value, "maximize") || !strcmp(role->text_value, "toggleMaximize") ||
             !strcmp(role->text_value, "restore"));
        if (control->draggable || control->snap_button) state->has_caption_regions = 1;
        { size_t parent = zsharp_window_parent(element);
          HWND parent_handle = state->window;
          if (parent) {
              size_t p; for (p=0;p<control_index;p++) if (state->controls[p].element == &window->elements[parent-1])
                  { parent_handle=state->controls[p].handle; break; }
          }
        { WCHAR *wide_class = utf8_to_wide(class_name);
          WCHAR *wide_text = utf8_to_wide(display_text);
          ZSharpUIProperty *border = find_property(element, "borderWidth");
          int borderless = border && measurement_pixels(border, scale, 1) == 0;
          if (borderless) style &= ~WS_BORDER;
        control->handle = wide_class && wide_text ? CreateWindowExW(
            (element->type == ZUI_TEXT_INPUT ||
             element->type == ZUI_DROPDOWN) && !borderless ? WS_EX_CLIENTEDGE :
            element->type == ZUI_TEXT ? WS_EX_TRANSPARENT : 0,
            wide_class, wide_text, style, x, y, width, height,
            parent_handle, (HMENU)(INT_PTR)(1000 + control_index),
            GetModuleHandleW(NULL), NULL) : NULL;
          free(wide_class); free(wide_text);
        }
        }
        if (control->handle == NULL) {
            snprintf(error, error_size,
                     "could not create UI element '%s'", element->name);
            return 0;
        }
        if (element->type == ZUI_CONTAINER) {
            SetWindowLongPtrA(control->handle,GWLP_USERDATA,(LONG_PTR)control);
            SetWindowLongPtrA(control->handle,GWLP_WNDPROC,(LONG_PTR)container_proc);
        }
        set_window_text_utf8(control->handle, display_text);
        if (element->type == ZUI_DROPDOWN && find_property(element,"borderRadius")) {
            SetWindowLongPtrW(control->handle,GWLP_USERDATA,(LONG_PTR)control);
            control->native_proc = (WNDPROC)SetWindowLongPtrW(control->handle,GWLP_WNDPROC,(LONG_PTR)dropdown_proc);
        }
        if (color_property != NULL) {
            control->text_color =
                parse_color(color_property->text_value, RGB(0, 0, 0));
            control->has_text_color = 1;
        }
        {
            ZSharpUIProperty *control_background =
                find_property(element, element->type == ZUI_DROPDOWN
                    ? "dropdownColor" : "backgroundColor");
            if (control_background != NULL &&
                control_background->text_value != NULL) {
                control->background = CreateSolidBrush(parse_color(
                    control_background->text_value, RGB(255, 255, 255)));
            }
        }
        if (element->type == ZUI_BUTTON) {
            ZSharpUIProperty *button_color =
                find_property(element, "buttonColor");
            if (role)
                SetWindowPos(control->handle, HWND_TOP, 0, 0, 0, 0,
                             SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
            SetWindowLongPtrW(control->handle, GWLP_USERDATA, (LONG_PTR)control);
            control->native_proc = (WNDPROC)SetWindowLongPtrW(
                control->handle, GWLP_WNDPROC, (LONG_PTR)button_proc);
            if (button_color != NULL) {
                control->button_color = parse_color(
                    button_color->text_value, RGB(240, 240, 240));
                control->has_button_color = 1;
                if (!zsharp_paint_parse(button_color->text_value,
                                        &control->button_paint,
                                        error, error_size)) return 0;
            }
        }
        if ((state->custom_title || control->draggable) && element->type != ZUI_CONTAINER &&
            !control->native_proc) {
            SetWindowLongPtrW(control->handle, GWLP_USERDATA, (LONG_PTR)control);
            control->native_proc = (WNDPROC)SetWindowLongPtrW(
                control->handle, GWLP_WNDPROC, (LONG_PTR)frame_child_proc);
        }
        control->font = create_element_font(element, scale,
                                             &control->owns_font);
        SendMessageA(control->handle, WM_SETFONT,
                     (WPARAM)control->font, TRUE);
        if (element->type == ZUI_DROPDOWN) {
            ZSharpUIProperty *options = find_property(element, "options");
            ZSharpUIProperty *selected = find_property(element, "selected");
            size_t option_index;
            for (option_index = 0; options != NULL &&
                 option_index < options->item_count; option_index++) {
                WCHAR *item = utf8_to_wide(options->items[option_index]);
                if (item != NULL) {
                    SendMessageW(control->handle, CB_ADDSTRING, 0,
                                 (LPARAM)item);
                    free(item);
                }
            }
            if (selected != NULL && selected->text_value != NULL) {
                WCHAR *item = utf8_to_wide(selected->text_value);
                if (item != NULL) {
                    LRESULT found = SendMessageW(control->handle,
                        CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)item);
                    if (found != CB_ERR)
                        SendMessageA(control->handle, CB_SETCURSEL,
                                     (WPARAM)found, 0);
                    free(item);
                }
            }
        } else if (element->type == ZUI_TEXT_INPUT) {
            ZSharpUIProperty *maximum = find_property(element, "maxLength");
            if (maximum != NULL && maximum->text_value != NULL) {
                unsigned long limit = strtoul(maximum->text_value, NULL, 10);
                if (limit > 0 && limit <= UINT_MAX)
                    SendMessageA(control->handle, EM_LIMITTEXT,
                                 (WPARAM)limit, 0);
            }
            ZSharpUIProperty *type = find_property(element, "type");
            ZSharpUIProperty *display = find_property(element, "display");
            control->is_image_input = type != NULL &&
                strcmp(type->text_value, "image") == 0;
            control->is_package_input = type != NULL &&
                strcmp(type->text_value, "package") == 0;
            control->is_multiline = !control->is_image_input &&
                !control->is_package_input &&
                status_property(element, "multiline", 0);
            control->placeholder_active = control->is_multiline &&
                display != NULL && display->text_value != NULL &&
                display->text_value[0] != '\0';
            if (!control->is_image_input && !control->is_package_input) {
                ZSharpUIProperty *padding = find_property(element, "padding");
                ZSharpUIProperty *padding_left = find_property(
                    element, "paddingLeft");
                ZSharpUIProperty *padding_right = find_property(
                    element, "paddingRight");
                int left = measurement_pixels(
                    padding_left == NULL ? padding : padding_left,
                    scale, 0);
                int right = measurement_pixels(
                    padding_right == NULL ? padding : padding_right,
                    scale, 0);
                SendMessageA(control->handle, EM_SETMARGINS,
                             EC_LEFTMARGIN | EC_RIGHTMARGIN,
                             MAKELPARAM(left, right));
            }
            if (!control->is_image_input && !control->is_package_input &&
                !control->is_multiline &&
                display != NULL &&
                display->text_value != NULL) {
                WCHAR *cue = utf8_to_wide(display->text_value);
                if (cue != NULL) {
                    SendMessageW(control->handle, 0x1501u, TRUE,
                                 (LPARAM)cue);
                    free(cue);
                }
            }
            update_multiline_scrollbar(control);
        }
        control_index++;
        state->control_count = control_index;
    }
    state->control_count = control_index;
    return 1;
}

static void cleanup_window_state(WindowState *state) {
    size_t index;
    win_fullscreen_unwatch(state);
    win_panel_free(state);
    remove_window_tray(state);
    for (index = 0; index < state->control_count; index++) {
        WindowControl *control = &state->controls[index];
        if (control->font != NULL && control->owns_font) {
            DeleteObject(control->font);
        }
        if (control->background != NULL) DeleteObject(control->background);
        release_control_image(control);
        zsharp_paint_free(&control->button_paint);
    }
    free(state->controls);
    if (state->window_background != NULL) {
        DeleteObject(state->window_background);
    }
    if (state->window_icon != NULL) DestroyIcon(state->window_icon);
    zsharp_paint_free(&state->background_paint);
}

static WindowControl *control_for_element(WindowState *state,
                                          ZSharpUIElement *element) {
    size_t index;
    for (index = 0; index < state->control_count; index++)
        if (state->controls[index].element == element) return &state->controls[index];
    return NULL;
}

static void replace_background_brush(WindowState *state) {
    HBRUSH replacement = CreateSolidBrush(paint_first_color(
        &state->background_paint, RGB(255, 255, 255)));
    if (replacement != NULL) {
        if (state->window_background != NULL)
            DeleteObject(state->window_background);
        state->window_background = replacement;
    }
}

static void resize_window_client(WindowState *state) {
    ZSharpUIElement *design = find_design(&state->program->window);
    RECT client;
    RECT outer = {0, 0, 0, 0};
    DWORD style;
    int width;
    int height;
    if (design == NULL || state->window == NULL) return;
    GetClientRect(state->window, &client);
    width = measurement_pixels(find_property(design, "width"), state->scale,
                               client.right - client.left);
    height = measurement_pixels(find_property(design, "height"), state->scale,
                                client.bottom - client.top);
    outer.right = width;
    outer.bottom = height;
    style = (DWORD)GetWindowLongPtrA(state->window, GWL_STYLE);
    if (!state->custom_title) AdjustWindowRect(&outer, style, FALSE);
    SetWindowPos(state->window, NULL, 0, 0, outer.right - outer.left,
                 outer.bottom - outer.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void position_window_from_design(WindowState *state) {
    ZSharpUIElement *design = find_design(&state->program->window);
    RECT bounds;
    int width;
    int height;
    int x;
    int y;
    if (design == NULL || state->window == NULL ||
        !GetWindowRect(state->window, &bounds)) return;
    width = bounds.right - bounds.left;
    height = bounds.bottom - bounds.top;
    win_panel_origin(state, width, height, &x, &y);
    SetWindowPos(state->window, NULL, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    win_panel_refresh(state);
}

static int set_window_property(void *data, const char *path,
                               ZSharpWindowValueType value_type,
                               const char *text_value, ZSharpUIUnit unit,
                               char *error, size_t error_size) {
    WindowState *state = (WindowState *)data;
    ZSharpUIElement *element = NULL;
    ZSharpUIProperty *property = NULL;
    WindowControl *control = NULL;
    int redraw_window = 0;
    int redraw_control = 0;
    int changed;
    if (!zsharp_window_model_set_tracked(state->program, path, value_type,
                                        text_value, unit, &element, &property,
                                        &changed, error, error_size)) return 0;
    if (!changed && strcmp(property->name, "focus") != 0 &&
        strcmp(property->name, "contents") != 0 &&
        strcmp(property->name, "file") != 0 && strcmp(property->name, "icon") != 0)
        return 1;
    if (element->type == ZUI_DESIGN) {
        if (strcmp(property->name, "title") == 0) {
            set_window_text_utf8(state->window, property->text_value);
            if (state->tray_registered &&
                !update_window_tray(state, error, error_size)) return 0;
        } else if (strcmp(property->name, "background") == 0) {
            ZSharpPaint replacement;
            memset(&replacement, 0, sizeof(replacement));
            if (!zsharp_paint_parse(property->text_value, &replacement,
                                    error, error_size)) return 0;
            zsharp_paint_free(&state->background_paint);
            state->background_paint = replacement;
            replace_background_brush(state);
            set_window_layer(state);
            redraw_window = 1;
        } else if (strcmp(property->name, "scalable") == 0) {
            LONG_PTR style = GetWindowLongPtrA(state->window, GWL_STYLE);
            if (property->status_value)
                style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
            else
                style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
            SetWindowLongPtrA(state->window, GWL_STYLE, style);
            SetWindowPos(state->window, NULL, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                         SWP_NOACTIVATE | SWP_FRAMECHANGED);
        } else if (strcmp(property->name, "width") == 0 ||
                   strcmp(property->name, "height") == 0) {
            resize_window_client(state);
            position_window_from_design(state);
        } else if (strcmp(property->name, "locationX") == 0 ||
                   strcmp(property->name, "locationY") == 0) {
            position_window_from_design(state);
        } else if (strcmp(property->name, "icon") == 0) {
            char *icon_path = join_path(state->project_root,
                                        property->text_value);
            HICON replacement = icon_path == NULL ? NULL : load_window_icon(
                icon_path, (int)(32.0 * state->scale + 0.5));
            free(icon_path);
            if (replacement == NULL) {
                snprintf(error, error_size, "could not load window icon '%s'",
                         property->text_value);
                return 0;
            }
            SendMessageA(state->window, WM_SETICON, ICON_BIG,
                         (LPARAM)replacement);
            SendMessageA(state->window, WM_SETICON, ICON_SMALL,
                         (LPARAM)replacement);
            if (state->window_icon != NULL) DestroyIcon(state->window_icon);
            state->window_icon = replacement;
            if (state->tray_registered &&
                !update_window_tray(state, error, error_size)) return 0;
        }
    } else {
        control = control_for_element(state, element);
        if (control == NULL) {
            snprintf(error, error_size, "UI element '%s' is not active",
                     element->name);
            return 0;
        }
        if (element->type == ZUI_CONTAINER && strcmp(property->name, "background") == 0) {
            redraw_control = 1;
        } else if (element->type == ZUI_CONTAINER &&
                   (strcmp(property->name, "visible") == 0 ||
                    strcmp(property->name, "scrollTo") == 0)) {
            layout_controls(state);
        } else if (strcmp(property->name, "content") == 0 ||
            strcmp(property->name, "text") == 0) {
            queue_control_text(state, control);
        } else if (strcmp(property->name, "contents") == 0) {
            control->placeholder_active = 0;
            set_window_text_utf8(control->handle, property->text_value);
            update_input_contents(control);
            update_multiline_scrollbar(control);
        } else if (element->type == ZUI_DROPDOWN &&
                   strcmp(property->name, "selected") == 0) {
            WCHAR *item = utf8_to_wide(property->text_value);
            LRESULT found = item == NULL ? CB_ERR : SendMessageW(
                control->handle, CB_FINDSTRINGEXACT, (WPARAM)-1,
                (LPARAM)item);
            free(item);
            if (found == CB_ERR) {
                snprintf(error, error_size,
                         "dropdown '%s' has no option named '%s'",
                         element->name, property->text_value);
                return 0;
            }
            SendMessageA(control->handle, CB_SETCURSEL, (WPARAM)found, 0);
            redraw_control = 1;
        } else if (strcmp(property->name, "focus") == 0) {
            if (win_panel_no_activate(state)) return 1;
            if (property->status_value) {
                SetFocus(control->handle);
            } else if (GetFocus() == control->handle) {
                SetFocus(state->window);
            }
        } else if (element->type == ZUI_TEXT &&
                   strcmp(property->name, "textAlign") == 0) {
            redraw_control = 1;
        } else if (strcmp(property->name, "display") == 0) {
            if (control->is_image_input) {
                SetWindowTextA(control->handle, property->text_value);
            } else if (control->is_multiline) {
                if (control->placeholder_active)
                    SetWindowTextA(control->handle, property->text_value);
            } else {
                WCHAR *cue = utf8_to_wide(property->text_value);
                if (cue != NULL) {
                    SendMessageW(control->handle, 0x1501u, TRUE, (LPARAM)cue);
                    free(cue);
                }
            }
        } else if (strcmp(property->name, "color") == 0 ||
                   strcmp(property->name, "textColor") == 0) {
            control->text_color = parse_color(property->text_value,
                                              RGB(0, 0, 0));
            control->has_text_color = 1;
            redraw_control = 1;
        } else if (strcmp(property->name, "buttonColor") == 0) {
            ZSharpPaint replacement;
            memset(&replacement, 0, sizeof(replacement));
            if (!zsharp_paint_parse(property->text_value, &replacement,
                                    error, error_size)) return 0;
            zsharp_paint_free(&control->button_paint);
            control->button_paint = replacement;
            control->button_color = paint_first_color(
                &replacement, RGB(240, 240, 240));
            control->has_button_color = 1;
            redraw_control = 1;
        } else if (strcmp(property->name, "dropdownColor") == 0) {
            if (control->background != NULL) DeleteObject(control->background);
            control->background = CreateSolidBrush(parse_color(
                property->text_value, RGB(255, 255, 255)));
            redraw_control = 1;
        } else if (strcmp(property->name, "file") == 0) {
            int width;
            int height;
            RECT bounds;
            char *image_path;
            HBITMAP replacement;
            GetClientRect(control->handle, &bounds);
            width = bounds.right - bounds.left;
            height = bounds.bottom - bounds.top;
            image_path = join_path(state->project_root, property->text_value);
            replacement = image_path == NULL ? NULL : load_image_bitmap(
                image_path, width, height);
            free(image_path);
            if (replacement == NULL) {
                snprintf(error, error_size, "could not load image '%s'",
                         property->text_value);
                return 0;
            }
            if (control_image_needed(control)) {
                set_control_image(control, replacement, width, height);
                redraw_control = 1;
            } else {
                DeleteObject(replacement);
                release_control_image(control);
            }
        }
        if (property->type == ZUI_PROPERTY_MEASUREMENT ||
            strcmp(property->name, "anchorX") == 0 ||
            strcmp(property->name, "anchorY") == 0)
            layout_controls(state);
    }
    if (redraw_window) {
        RedrawWindow(state->window, NULL, NULL,
                     RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_NOERASE);
    } else if (redraw_control && control != NULL && IsWindowVisible(control->handle)) {
        HWND parent = GetParent(control->handle);
        invalidate_bounds(parent, control_bounds(control->handle, parent));
    }
    return 1;
}

static int window_is_cancelled(void *data) {
    WindowState *state = (WindowState *)data;
    return InterlockedCompareExchange(&state->closing, 0, 0) != 0;
}

static int runtime_prepare_audio(void *data, char *error, size_t error_size) {
    WindowState *state = data;
    LONG result;
    if (GetCurrentThreadId() == state->ui_thread_id) {
        if (!window_is_cancelled(state)) prepare_window_audio_ui(state);
    } else if (InterlockedCompareExchange(&state->audio_result, 0, 0) == 0 &&
               !window_is_cancelled(state) && !PostMessageA(state->window, ZSHARP_WM_PREPARE_AUDIO, 0, 0)) {
        snprintf(error, error_size, "could not request audio initialization");
        return 0;
    }
    /* The request contains no worker-owned data. Closing the window cancels
     * the wait before the UI thread joins the script workers. */
    while ((result = InterlockedCompareExchange(&state->audio_result, 0, 0)) == 0 &&
           !window_is_cancelled(state)) Sleep(1);
    if (result == 1) return 1;
    snprintf(error, error_size, "%s",
             result == -1 ? state->audio_error : "the window is closing");
    return 0;
}

static void window_request_close(void *data) {
    WindowState *state = (WindowState *)data;
    if (state == NULL) return;
    InterlockedExchange(&state->closing, 1);
    if (state->window != NULL) PostMessageA(state->window, WM_CLOSE, 0, 0);
}

static void window_task_finished(void *data) {
    WindowState *state = data;
    if (!window_is_cancelled(state))
        PostMessageA(state->window, ZSHARP_WM_TASK_FINISHED, 0, 0);
}

static int runtime_request_window_quit(void *data,
                                        ZSharpApplicationQuitMode mode,
                                        char *error, size_t error_size) {
    WindowState *state = (WindowState *)data;
    WindowQuitRequest request;
    if (state == NULL) {
        snprintf(error, error_size, "there is no active application window");
        return 0;
    }
    if (GetCurrentThreadId() == state->ui_thread_id)
        return window_request_quit_ui(state, mode, error, error_size);
    if (window_is_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    memset(&request, 0, sizeof(request));
    request.mode = mode;
    SendMessageA(state->window, ZSHARP_WM_REQUEST_QUIT, 0, (LPARAM)&request);
    if (!request.result)
        snprintf(error, error_size, "%s", request.error[0] == '\0'
                 ? "the window is closing" : request.error);
    return request.result;
}

static int runtime_set_window_property(void *data, const char *path,
                                       ZSharpWindowValueType value_type,
                                       const char *text_value,
                                       ZSharpUIUnit unit, char *error,
                                       size_t error_size) {
    WindowState *state = (WindowState *)data;
    WindowPropertyRequest request;
    if (GetCurrentThreadId() == state->ui_thread_id) {
        return set_window_property(data, path, value_type, text_value, unit,
                                   error, error_size);
    }
    if (window_is_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    memset(&request, 0, sizeof(request));
    request.state = state;
    request.path = path;
    request.value_type = value_type;
    request.text_value = text_value;
    request.unit = unit;
    SendMessageA(state->window, ZSHARP_WM_SET_PROPERTY, 0,
                 (LPARAM)&request);
    if (!request.result) {
        snprintf(error, error_size, "%s",
                 request.error[0] == '\0' ? "the window is closing"
                                           : request.error);
    }
    return request.result;
}

static int get_window_property_ui(WindowState *state, const char *path,
                                  ZSharpWindowReadType *value_type,
                                  char **text_value, char *error,
                                  size_t error_size) {
    ZSharpUIElement *element = NULL;
    ZSharpWindowInputField field;
    WindowControl *control;
    ZSharpUIProperty *contents;
    size_t total_characters;
    size_t total_lines;
    size_t current_line;
    size_t current_column;
    size_t cursor = 0;
    if (!zsharp_window_model_resolve_input(
            state->program, path, &element, &field, error, error_size))
        return 0;
    control = control_for_element(state, element);
    if (control == NULL || control->handle == NULL) {
        snprintf(error, error_size, "textInput '%s' is not active",
                 element->name);
        return 0;
    }
    if (element->type == ZUI_DROPDOWN) {
        contents = find_property(element, "selected");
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
    update_input_contents(control);
    contents = find_property(element, "contents");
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
    if (!control->placeholder_active) {
        DWORD selection_start = 0;
        DWORD selection_end = 0;
        SendMessageA(control->handle, EM_GETSEL, (WPARAM)&selection_start,
                     (LPARAM)&selection_end);
        cursor = (size_t)selection_end;
    }
    zsharp_window_text_metrics(contents->text_value, cursor,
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

static int runtime_get_window_property(void *data, const char *path,
                                       ZSharpWindowReadType *value_type,
                                       char **text_value, char *error,
                                       size_t error_size) {
    WindowState *state = (WindowState *)data;
    WindowReadRequest request;
    if (GetCurrentThreadId() == state->ui_thread_id)
        return get_window_property_ui(state, path, value_type, text_value,
                                      error, error_size);
    if (window_is_cancelled(state)) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    memset(&request, 0, sizeof(request));
    request.state = state;
    request.path = path;
    SendMessageA(state->window, ZSHARP_WM_GET_PROPERTY, 0,
                 (LPARAM)&request);
    if (!request.result) {
        snprintf(error, error_size, "%s",
                 request.error[0] == '\0' ? "the window read failed"
                                           : request.error);
        return 0;
    }
    *value_type = request.value_type;
    *text_value = request.text_value;
    return 1;
}

static int wait_with_window_events(void *data, const char *milliseconds,
                                   char *error, size_t error_size) {
    WindowState *state = (WindowState *)data;
    char *end;
    double parsed = strtod(milliseconds, &end);
    ULONGLONG duration;
    ULONGLONG deadline;
    if (end == milliseconds || *end != '\0' || !isfinite(parsed) ||
        parsed < 0.0 || parsed > 604800000.0) {
        snprintf(error, error_size,
                 "wait/delay must be between 0ms and 604800000ms");
        return 0;
    }
    duration = (ULONGLONG)(parsed + 0.5);
    deadline = GetTickCount64() + duration;
    if (GetCurrentThreadId() != state->ui_thread_id) {
        while (GetTickCount64() < deadline) {
            ULONGLONG now = GetTickCount64();
            DWORD remaining = (DWORD)((deadline - now) > 10
                ? 10 : deadline - now);
            if (window_is_cancelled(state)) {
                snprintf(error, error_size, "the window is closing");
                return 0;
            }
            Sleep(remaining);
        }
        return !window_is_cancelled(state);
    }
    while (GetTickCount64() < deadline) {
        MSG message;
        ULONGLONG now = GetTickCount64();
        DWORD remaining = (DWORD)((deadline - now) > 50 ? 50 : deadline - now);
        MsgWaitForMultipleObjects(0, NULL, FALSE, remaining, QS_ALLINPUT);
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                PostQuitMessage((int)message.wParam);
                snprintf(error, error_size,
                         "the window closed during wait/delay");
                return 0;
            }
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
    }
    return 1;
}

static int create_native_window(WindowState *state, WindowGroup *group,
                      ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size) {
    ZSharpUIElement *design = find_design(&program->window);
    ZSharpUIProperty *title;
    ZSharpUIProperty *background;
    ZSharpUIProperty *width_property;
    ZSharpUIProperty *height_property;
    ZSharpUIProperty *scalable;
    ZSharpUIProperty *icon;
    WNDCLASSEXA window_class;
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT area;
    double scale = display_scale();
    int screen_width = GetSystemMetrics(SM_CXSCREEN);
    int screen_height = GetSystemMetrics(SM_CYSCREEN);
    int client_width;
    int client_height;
    int outer_width;
    int outer_height;
    int x;
    int y;
    if (getenv("ZSHARP_WINDOW_FORCE_FAILURE") != NULL) {
        snprintf(error, error_size, "forced window launch failure");
        return 0;
    }
    if (design == NULL) {
        snprintf(error, error_size, "window bytecode has no design");
        return 0;
    }
    title = find_property(design, "title");
    background = find_property(design, "background");
    width_property = find_property(design, "width");
    height_property = find_property(design, "height");
    scalable = find_property(design, "scalable");
    icon = find_property(design, "icon");
    state->group = group;
    state->program = program;
    if (!win_panel_init(state, design, &screen_width, &screen_height, &scale, error, error_size)) return 0;
    ZSharpUIProperty *edge = find_property(design, "edge");
    int horizontal = edge && (!strcmp(edge->text_value, "top") || !strcmp(edge->text_value, "bottom"));
    int vertical = edge && (!strcmp(edge->text_value, "left") || !strcmp(edge->text_value, "right"));
    client_width = measurement_pixels(
        width_property, scale, horizontal ? screen_width : screen_width / 4);
    client_height = measurement_pixels(
        height_property, scale, vertical ? screen_height : screen_height / 4);
    ZSharpUIProperty *title_bar = find_property(design, "titleBar");
    state->custom_title = title_bar && title_bar->text_value && !strcmp(title_bar->text_value, "custom");
    state->has_caption_regions = state->custom_title;
    state->project_root = project_root;
    state->callback = callback;
    state->callback_data = user_data;
    state->scale = scale;
    state->screen_width = screen_width;
    state->screen_height = screen_height;
    state->layout_width = client_width;
    state->layout_height = client_height;
    state->rendered_scale = 1.0;
    state->ui_thread_id = GetCurrentThreadId();
    state->taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    state->runtime.state = state;
    state->runtime.set_property = runtime_set_window_property;
    state->runtime.get_property = runtime_get_window_property;
    state->runtime.wait = wait_with_window_events;
    state->runtime.is_cancelled = window_is_cancelled;
    state->runtime.request_close = close_window_group;
    state->runtime.request_quit = runtime_request_window_quit;
    state->runtime.prepare_audio = runtime_prepare_audio;
    state->runtime.task_finished = window_task_finished;
    state->runtime.window_command = runtime_window_command;
    if (!zsharp_paint_parse(
            background == NULL ? "#FFFFFF" : background->text_value,
            &state->background_paint, error, error_size)) {
        return 0;
    }
    state->window_background = CreateSolidBrush(parse_color(
        background == NULL ? NULL : background->text_value,
        paint_first_color(&state->background_paint, RGB(255, 255, 255))));
    if (state->window_background == NULL) {
        snprintf(error, error_size, "could not create the window background");
        return 0;
    }
    memset(&window_class, 0, sizeof(window_class));
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = GetModuleHandleA(NULL);
    window_class.hCursor = LoadCursor(NULL, IDC_ARROW);
    window_class.hbrBackground = NULL;
    window_class.lpszClassName = WINDOW_CLASS_NAME;
    if (!RegisterClassExA(&window_class) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        snprintf(error, error_size, "could not register the Z# window class");
        return 0;
    }
    if (scalable != NULL && !scalable->status_value) {
        style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    area.left = 0;
    area.top = 0;
    area.right = client_width;
    area.bottom = client_height;
    if (!state->custom_title) AdjustWindowRect(&area, style, FALSE);
    outer_width = area.right - area.left;
    outer_height = area.bottom - area.top;
    win_panel_origin(state, outer_width, outer_height, &x, &y);
    state->window = CreateWindowExA(
        win_panel_exstyle(state), WINDOW_CLASS_NAME,
        title == NULL ? program->window.name : title->text_value,
        style, x, y, outer_width, outer_height, NULL, NULL,
        GetModuleHandleA(NULL), state);
    if (state->window == NULL) {
        snprintf(error, error_size, "could not create the Z# window");
        return 0;
    }
    if (state->custom_title) {
        extend_custom_frame(state->window);
        SetWindowPos(state->window, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    state->window_icon = initial_window_icon(
        project_root, program->project_id, icon == NULL ? NULL : icon->text_value,
        (int)(32.0 * scale + 0.5));
    if (state->window_icon != NULL) {
        SendMessageA(state->window, WM_SETICON, ICON_BIG,
                     (LPARAM)state->window_icon);
        SendMessageA(state->window, WM_SETICON, ICON_SMALL,
                     (LPARAM)state->window_icon);
    }
    if (!create_controls(state, client_width, client_height, scale,
                         error, error_size)) {
        return 0;
    }
    set_window_layer(state);
    layout_controls(state);
    state->counted = 1;
    group->live++;
    if (!win_panel_show(state, error, error_size)) return 0;
    UpdateWindow(state->window);
    return 1;
}

int zsharp_window_run_group(ZSharpWindowEntry *entries, size_t count,
                            const char *project_root, ZSharpWindowCallback callback,
                            void *user_data, char *error, size_t error_size) {
    WindowGroup group = {.count = count};
    MSG message;
    int result = 0;
    int started = 0;
    char autoclose[32] = {0};
    if (!count || !entries || !(group.items = calloc(count, sizeof(*group.items)))) {
        snprintf(error, error_size, "could not allocate application windows");
        return 0;
    }
    /* Keep every runtime at a stable address, even if its HWND closes while
     * callbacks belonging to a different window are still in flight. */
    for (size_t i = 0; i < count; ++i) {
        WindowState *state = &group.items[i];
        if (!create_native_window(state, &group, entries[i].program, project_root,
                                  callback, user_data, error, error_size)) goto done;
        entries[i].runtime = &state->runtime;
    }
    started = 1;
    if (getenv("ZSHARP_DISABLE_PROJECT_STARTS") == NULL &&
        !callback(user_data, ZSHARP_WINDOW_PROJECT_STARTS, entries[0].runtime,
                  error, error_size)) goto done;
    const char *autorun = getenv("ZSHARP_WINDOW_AUTORUN_CALLBACK");
    if (autorun && *autorun &&
        !callback(user_data, autorun, entries[0].runtime, error, error_size)) goto done;
    DWORD length = GetEnvironmentVariableA("ZSHARP_WINDOW_AUTOCLOSE_MS", autoclose, sizeof(autoclose));
    if (length && length < sizeof(autoclose)) {
        unsigned long milliseconds = strtoul(autoclose, NULL, 10);
        if (milliseconds > 0 && milliseconds <= UINT_MAX)
            for (size_t i = 0; i < count; ++i)
                SetTimer(group.items[i].window, 1, (UINT)milliseconds, NULL);
    }
    group.pumping = 1;
    if (!group.live) PostQuitMessage(0);
    while ((result = GetMessageA(&message, NULL, 0, 0)) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
            !(GetKeyState(VK_SHIFT) & 0x8000)) {
            WindowControl *control = NULL;
            for (size_t i = 0; !control && i < count; ++i)
                if (group.items[i].counted) control = find_control(&group.items[i], message.hwnd);
            if (control && control->element->type == ZUI_TEXT_INPUT &&
                find_property(control->element, "submit")) {
                if (!(message.lParam & (1L << 30))) {
                    update_input_contents(control);
                    run_callback(control->state, control->element, "submit");
                }
                continue;
            }
        }
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
    if (result < 0) {
        snprintf(error, error_size, "the Windows event loop failed");
        result = 0;
    } else result = 1;
done:
    group.pumping = 0;
    for (size_t i = 0; i < count; ++i)
        InterlockedExchange(&group.items[i].closing, 1);
    for (size_t i = count; i-- > 0;) {
        WindowState *state = &group.items[i];
        if (state->window && IsWindow(state->window) &&
            (WindowState *)GetWindowLongPtrA(state->window, GWLP_USERDATA) == state)
            DestroyWindow(state->window);
    }
    if (started) {
        char ignored[512] = {0};
        if (!callback(user_data, ZSHARP_WINDOW_TASKS_STOP, entries[0].runtime,
                      result ? error : ignored, result ? error_size : sizeof(ignored))) result = 0;
    }
    for (size_t i = count; i-- > 0;) {
        if (group.items[i].program) cleanup_window_state(&group.items[i]);
        entries[i].runtime = NULL;
    }
    free(group.items);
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
    size_t headline_length = strlen(headline == NULL ? "Z# Hub" : headline);
    size_t reason_length = strlen(reason == NULL ? "" : reason);
    char *message = (char *)malloc(headline_length + reason_length + 4);
    int result;
    if (message == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    if (reason_length == 0)
        snprintf(message, headline_length + reason_length + 4, "%s",
                 headline == NULL ? "Z# Hub" : headline);
    else
        snprintf(message, headline_length + reason_length + 4, "%s\n\n%s",
                 headline == NULL ? "Z# Hub" : headline, reason);
    result = MessageBoxA(NULL, message, "Z# Hub", MB_OK | MB_ICONINFORMATION);
    free(message);
    if (result == 0) {
        snprintf(error, error_size, "could not open the Z# Hub");
        return 0;
    }
    return 1;
}

#endif
