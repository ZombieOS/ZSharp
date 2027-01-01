#include "window_android.h"

#include "window/paint.h"
#include "window/window_layout.h"
#include "window/window_runtime.h"
#ifdef ZSHARP_PLAYER_ONLY
#include "player_runtime.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <jni.h>
#endif

typedef struct WindowTexture {
    SDL_Texture *texture;
    char *key;
    uint32_t color;
    int width, height, font_size, options;
} WindowTexture;

struct ZSharpAndroidWindow {
    ZSharpProgram *program;
    const char *root;
    ZSharpWindowCallback callback;
    void *callback_data;
    ZSharpWindowRuntime runtime;
    ZSharpUIElement *design;
    SDL_Mutex *mutex;
    SDL_AtomicInt cancelled;
    SDL_AtomicInt dirty;
    SDL_Renderer *renderer;
    ZSharpLayoutRect *rectangles;
    SDL_FRect *clips;
    WindowTexture *textures;
    size_t focus, dropdown;
    int width, height;
    float scale;
    char callback_error[512];
};

static const ZSharpUIProperty *property(const ZSharpUIElement *element, const char *name) {
    for (size_t i = 0; i < element->property_count; ++i) {
        if (strcmp(element->properties[i].name, name) == 0) return &element->properties[i];
    }
    return NULL;
}

static const char *value(const ZSharpUIElement *element, const char *name, const char *fallback) {
    const ZSharpUIProperty *field = property(element, name);
    return field != NULL && field->text_value != NULL ? field->text_value : fallback;
}

static float measurement(const ZSharpUIElement *element, const char *name,
                         float scale, float fallback) {
    const ZSharpUIProperty *field = property(element, name);
    if (field == NULL || field->text_value == NULL) return fallback * scale;
    double amount = strtod(field->text_value, NULL);
    if (!isfinite(amount)) return fallback * scale;
    if (field->unit == ZUI_UNIT_ZU) amount *= 4;
    return (float)fmax(-1000000, fmin(amount * scale, 1000000));
}

static void default_size(const ZSharpUIElement *element, float *width, float *height) {
    switch (element->type) {
        case ZUI_CONTAINER: *width = 260; *height = 160; break;
        case ZUI_IMAGE: *width = 120; *height = 120; break;
        case ZUI_TEXT: *width = 230; *height = 36; break;
        case ZUI_TEXT_INPUT: *width = 230; *height = 48; break;
        case ZUI_DROPDOWN: *width = 200; *height = 48; break;
        default: *width = 132; *height = 48; break;
    }
}

static int layout(ZSharpAndroidWindow *view, int width, int height, float scale) {
    ZSharpWindow *window = &view->program->window;
    float design_width = measurement(view->design, "width", 1, 360);
    float design_height = measurement(view->design, "height", 1, 640);
    float legacy_scale = fminf(scale, fminf(width / fmaxf(1, design_width),
                                           height / fmaxf(1, design_height)));
    SDL_FRect bounds = {0, 0, (float)width, (float)height};
    for (size_t i = 0; i < window->element_count; ++i) {
        ZSharpUIElement *element = &window->elements[i];
        ZSharpLayoutRect *rect = &view->rectangles[i];
        float w, h;
        default_size(element, &w, &h);
        w = measurement(element, "width", legacy_scale, w);
        h = measurement(element, "height", legacy_scale, h);
        float ox = measurement(element, "locationX", legacy_scale, 0);
        float oy = measurement(element, "locationY", legacy_scale, 0);
        const char *ax = value(element, "anchorX", "");
        const char *ay = value(element, "anchorY", "");
        float x = (width - w) * 0.5f + ox;
        float y = (height - h) * 0.5f - oy;
        if (strcmp(ax, "left") == 0) x = ox;
        if (strcmp(ax, "right") == 0) x = width - w - ox;
        if (strcmp(ay, "top") == 0) y = oy;
        if (strcmp(ay, "bottom") == 0) y = height - h - oy;
        *rect = (ZSharpLayoutRect){.x = x, .y = y, .width = fmaxf(w, 0), .height = fmaxf(h, 0)};
    }
    if (!zsharp_window_layout(window, width, height, scale, view->rectangles)) return 0;
    for (size_t i = 0; i < window->element_count; ++i) {
        const ZSharpLayoutRect *rect = &view->rectangles[i];
        SDL_FRect element = {(float)rect->x, (float)rect->y, (float)rect->width, (float)rect->height};
        size_t parent = zsharp_window_parent(&window->elements[i]);
        const SDL_FRect *clip = parent != 0 && parent <= i ? &view->clips[parent - 1] : &bounds;
        view->clips[i] = (SDL_FRect){0};
        if (!rect->hidden) SDL_GetRectIntersectionFloat(&element, clip, &view->clips[i]);
    }
    view->width = width;
    view->height = height;
    view->scale = scale;
    return 1;
}

static uint32_t color(const char *text, uint32_t fallback) {
    uint32_t rgb;
    unsigned char alpha;
    return text != NULL && zsharp_color_parse(text, &rgb, &alpha)
        ? ((uint32_t)alpha << 24) | rgb : fallback;
}

static void render_color(SDL_Renderer *renderer, uint32_t argb) {
    SDL_SetRenderDrawColor(renderer, (Uint8)(argb >> 16), (Uint8)(argb >> 8),
                           (Uint8)argb, (Uint8)(argb >> 24));
}

static void paint_background(SDL_Renderer *renderer, const SDL_FRect *area,
                            const char *value_text, uint32_t fallback) {
    ZSharpPaint paint = {0};
    char ignored[64];
    if (value_text == NULL || !zsharp_paint_parse(value_text, &paint, ignored, sizeof(ignored))) {
        render_color(renderer, fallback);
        SDL_RenderFillRect(renderer, area);
        return;
    }
    if (paint.kind == ZSHARP_PAINT_SOLID) {
        render_color(renderer, ((uint32_t)paint.alphas[0] << 24) | paint.colors[0]);
        SDL_RenderFillRect(renderer, area);
    } else {
        /* Small tiles also work with the software renderer used for OpenXR. */
        double radians = paint.degrees * (3.14159265358979323846 / 180);
        double dx = sin(radians), dy = -cos(radians);
        double edge = fmax(.001, fabs(dx) + fabs(dy));
        int columns = paint.kind == ZSHARP_PAINT_LINEAR && fabs(dx) < .001 ? 1 : 24;
        int rows = paint.kind == ZSHARP_PAINT_LINEAR && fabs(dy) < .001 ? 1 : 24;
        for (int y = 0; y < rows; ++y) {
            float y0 = area->y + area->h * y / rows;
            float y1 = area->y + area->h * (y + 1) / rows;
            for (int x = 0; x < columns; ++x) {
                float x0 = area->x + area->w * x / columns;
                float x1 = area->x + area->w * (x + 1) / columns;
                double u = (x + .5) / columns - .5, v = (y + .5) / rows - .5;
                double position = paint.kind == ZSHARP_PAINT_LINEAR
                    ? .5 + (u * dx + v * dy) / edge : hypot(u, v) * 2;
                SDL_FRect tile = {x0, y0, x1 - x0, y1 - y0};
                render_color(renderer, ((uint32_t)zsharp_paint_alpha_sample(&paint, position) << 24) |
                                       zsharp_paint_sample(&paint, position));
                SDL_RenderFillRect(renderer, &tile);
            }
        }
    }
    zsharp_paint_free(&paint);
}

static void texture_clear(WindowTexture *cache) {
    if (cache->texture != NULL) SDL_DestroyTexture(cache->texture);
    free(cache->key);
    *cache = (WindowTexture){0};
}

#ifdef __ANDROID__
static SDL_Texture *android_label(SDL_Renderer *renderer, const char *label, int width,
                                  int height, int font_size, uint32_t argb, int options) {
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    SDL_Texture *texture = NULL;
    if (env == NULL || width < 1 || height < 1 || (size_t)width * height > 4194304 ||
        strlen(label) > 1024 * 1024 || (*env)->PushLocalFrame(env, 12) != 0) return NULL;
    /* Use the activity's loader because an SDL native thread may otherwise
     * only see the platform classes. No Java view APIs are called here. */
    jobject activity = SDL_GetAndroidActivity();
    jclass activity_class = activity != NULL ? (*env)->GetObjectClass(env, activity) : NULL;
    jmethodID loader_method = activity_class != NULL ?
        (*env)->GetMethodID(env, activity_class, "getClassLoader", "()Ljava/lang/ClassLoader;") : NULL;
    jobject loader = loader_method != NULL ? (*env)->CallObjectMethod(env, activity, loader_method) : NULL;
    jclass loader_class = loader != NULL ? (*env)->GetObjectClass(env, loader) : NULL;
    jmethodID load_method = loader_class != NULL ?
        (*env)->GetMethodID(env, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;") : NULL;
    jstring class_name = load_method != NULL ?
        (*env)->NewStringUTF(env, "com.zombieos.zsharp.mobile.WindowText") : NULL;
    jclass raster = class_name != NULL ?
        (jclass)(*env)->CallObjectMethod(env, loader, load_method, class_name) : NULL;
    jmethodID method = raster != NULL ?
        (*env)->GetStaticMethodID(env, raster, "rasterize", "([BIIIII)[I") : NULL;
    jsize length = (jsize)strlen(label);
    jbyteArray bytes = method != NULL ? (*env)->NewByteArray(env, length) : NULL;
    if (bytes != NULL) {
        (*env)->SetByteArrayRegion(env, bytes, 0, length, (const jbyte *)label);
        jintArray pixels = !(*env)->ExceptionCheck(env) ?
            (jintArray)(*env)->CallStaticObjectMethod(env, raster, method, bytes,
                                                    width, height, font_size, (jint)argb, options) : NULL;
        if (pixels != NULL && (*env)->GetArrayLength(env, pixels) == width * height) {
            jint *data = (*env)->GetIntArrayElements(env, pixels, NULL);
            if (data != NULL) {
                texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                            SDL_TEXTUREACCESS_STATIC, width, height);
                if (texture != NULL && !SDL_UpdateTexture(texture, NULL, data, width * 4)) {
                    SDL_DestroyTexture(texture);
                    texture = NULL;
                }
                (*env)->ReleaseIntArrayElements(env, pixels, data, JNI_ABORT);
            }
        }
    }
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->PopLocalFrame(env, NULL);
    return texture;
}
#endif

static void draw_label(SDL_Renderer *renderer, WindowTexture *cache, SDL_FRect rect,
                       const char *label, float font, uint32_t argb, int options) {
    if (label[0] == '\0' || rect.w < 1 || rect.h < 1) return;
#ifdef __ANDROID__
    int width = (int)fminf(rect.w, 4096), height = (int)fminf(rect.h, 4096);
    int font_size = (int)fmaxf(1, fminf(font, 512));
    if (cache != NULL && (cache->key == NULL || strcmp(cache->key, label) != 0 ||
        cache->width != width || cache->height != height || cache->font_size != font_size ||
        cache->color != argb || cache->options != options)) {
        texture_clear(cache);
        cache->key = zsharp_copy_text(label, strlen(label));
        cache->width = width;
        cache->height = height;
        cache->font_size = font_size;
        cache->color = argb;
        cache->options = options;
        cache->texture = android_label(renderer, label, width, height, font_size, argb, options);
        if (cache->texture != NULL) SDL_SetTextureBlendMode(cache->texture, SDL_BLENDMODE_BLEND);
    }
    if (cache != NULL && cache->texture != NULL) {
        SDL_FRect fitted = {rect.x, rect.y, (float)width, (float)height};
        SDL_RenderTexture(renderer, cache->texture, NULL, &fitted);
        return;
    }
#else
    (void)cache;
#endif
    float scale = fmaxf(1, font / 8);
    float x = rect.x, y = rect.y;
    float estimate = (float)strlen(label) * scale * 8;
    if ((options & 3) == 1) x += fmaxf(0, (rect.w - estimate) / 2);
    if ((options & 3) == 2) x += fmaxf(0, rect.w - estimate);
    if ((options & 4) != 0) y += fmaxf(0, (rect.h - font) / 2);
    render_color(renderer, argb);
    SDL_SetRenderScale(renderer, scale, scale);
    SDL_RenderDebugText(renderer, x / scale, y / scale, label);
    SDL_SetRenderScale(renderer, 1, 1);
}

static int relative_image_path(const char *path) {
    const char *segment = path;
    if (strpbrk(path, ":\\") != NULL) return 0;
    for (const char *cursor = path; ; ++cursor) {
        if (*cursor != '/' && *cursor != '\0') continue;
        size_t length = (size_t)(cursor - segment);
        if (length == 0 || (length == 1 && segment[0] == '.') ||
            (length == 2 && segment[0] == '.' && segment[1] == '.')) return 0;
        if (*cursor == '\0') return 1;
        segment = cursor + 1;
    }
}

static void draw_image(ZSharpAndroidWindow *view, size_t index, const SDL_FRect *rect) {
    const char *file = value(&view->program->window.elements[index], "file", "");
    WindowTexture *cache = &view->textures[index];
    if (cache->key == NULL || strcmp(cache->key, file) != 0) {
        texture_clear(cache);
        cache->key = zsharp_copy_text(file, strlen(file));
        if (relative_image_path(file)) {
            size_t length = strlen(view->root) + strlen(file) + 2;
            char *path = malloc(length);
            if (path != NULL) {
                snprintf(path, length, "%s/%s", view->root, file);
                SDL_Surface *image = SDL_LoadSurface(path);
                if (image != NULL) {
                    cache->texture = SDL_CreateTextureFromSurface(view->renderer, image);
                    SDL_DestroySurface(image);
                }
                free(path);
            }
        }
    }
    if (cache->texture != NULL) SDL_RenderTexture(view->renderer, cache->texture, NULL, rect);
}

static SDL_FRect dropdown_row(const ZSharpAndroidWindow *view, size_t option, size_t count) {
    const ZSharpLayoutRect *rect = &view->rectangles[view->dropdown];
    float row_height = (float)fmax(rect->height, 34 * view->scale);
    float below = (float)(rect->y + rect->height);
    float above = (float)rect->y - row_height * count;
    if (above > 0 && below + row_height * count > view->height) below = above;
    return (SDL_FRect){(float)rect->x, below + option * row_height,
                       (float)rect->width, row_height};
}

int zsharp_android_window_draw(ZSharpAndroidWindow *view, SDL_Renderer *renderer,
                               int width, int height, float scale) {
    if (view == NULL || renderer == NULL || width < 1 || height < 1 ||
        !(scale > 0) || !isfinite(scale)) return 0;
    SDL_LockMutex(view->mutex);
    SDL_SetAtomicInt(&view->dirty, 0);
    if (!layout(view, width, height, scale)) {
        SDL_UnlockMutex(view->mutex);
        return 0;
    }
    ZSharpWindow *window = &view->program->window;
    if (view->renderer != renderer) {
        for (size_t i = 0; i < window->element_count; ++i) texture_clear(&view->textures[i]);
        view->renderer = renderer;
    }
    SDL_SetRenderClipRect(renderer, NULL);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_FRect area = {0, 0, (float)width, (float)height};
    paint_background(renderer, &area, value(view->design, "background", NULL), 0xff182131);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (size_t i = 0; i < window->element_count; ++i) {
        const ZSharpUIElement *element = &window->elements[i];
        const ZSharpLayoutRect *layout_rect = &view->rectangles[i];
        const SDL_FRect *clip = &view->clips[i];
        SDL_Rect integer_clip = {(int)clip->x, (int)clip->y, (int)ceilf(clip->w), (int)ceilf(clip->h)};
        SDL_FRect rect = {(float)layout_rect->x, (float)layout_rect->y,
                          (float)layout_rect->width, (float)layout_rect->height};
        if (element->type == ZUI_DESIGN || clip->w <= 0 || clip->h <= 0) continue;
        SDL_SetRenderClipRect(renderer, &integer_clip);
        float font = measurement(element, "fontSize", scale, 16);
        uint32_t argb = color(value(element, "color", NULL), 0xfff5f8ff);
        const char *align = value(element, "textAlign", "left");
        int text_options = strcmp(align, "center") == 0 ? 1 : strcmp(align, "right") == 0 ? 2 : 0;
        const char *label = NULL;
        switch (element->type) {
            case ZUI_CONTAINER:
                paint_background(renderer, &rect, value(element, "background", NULL), 0x00000000);
                break;
            case ZUI_TEXT:
                label = value(element, "content", "");
                break;
            case ZUI_BUTTON:
                paint_background(renderer, &rect, value(element, "buttonColor", NULL), 0xff3965ba);
                argb = color(value(element, "textColor", NULL), 0xffffffff);
                label = value(element, "text", "");
                text_options = 5;
                break;
            case ZUI_IMAGE:
                draw_image(view, i, &rect);
                break;
            case ZUI_TEXT_INPUT: {
                const ZSharpUIProperty *multiline = property(element, "multiline");
                paint_background(renderer, &rect, NULL, view->focus == i ? 0xff334d78 : 0xff27344b);
                label = value(element, "contents", "");
                if (label[0] == '\0') {
                    label = value(element, "display", "");
                    argb = 0xffb9c8e0;
                }
                rect.x += 8 * scale;
                rect.w -= 16 * scale;
                if (multiline == NULL || !multiline->status_value) text_options |= 4;
                break;
            }
            case ZUI_DROPDOWN:
                paint_background(renderer, &rect, value(element, "dropdownColor", NULL), 0xff27344b);
                argb = color(value(element, "textColor", NULL), 0xffffffff);
                label = value(element, "selected", "");
                text_options = 5;
                break;
            default: break;
        }
        if (label != NULL) draw_label(renderer, &view->textures[i], rect, label, font, argb, text_options);
    }
    SDL_SetRenderClipRect(renderer, NULL);
    if (view->dropdown != SIZE_MAX) {
        const ZSharpUIElement *element = &window->elements[view->dropdown];
        const ZSharpUIProperty *options = property(element, "options");
        size_t count = options != NULL ? options->item_count : 0;
        for (size_t i = 0; i < count; ++i) {
            SDL_FRect row = dropdown_row(view, i, count);
            if (row.y + row.h <= 0 || row.y >= height) continue;
            paint_background(renderer, &row, value(element, "dropdownColor", NULL), 0xff27344b);
            WindowTexture option_text = {0};
            draw_label(renderer, &option_text, row, options->items[i],
                       measurement(element, "fontSize", scale, 16),
                       color(value(element, "textColor", NULL), 0xffffffff), 5);
            texture_clear(&option_text);
        }
    }
    SDL_UnlockMutex(view->mutex);
    return 1;
}

int zsharp_android_window_dirty(ZSharpAndroidWindow *view) {
    return view != NULL && SDL_GetAtomicInt(&view->dirty);
}

int zsharp_android_window_cancelled(ZSharpAndroidWindow *view) {
    return view == NULL || SDL_GetAtomicInt(&view->cancelled);
}

static int window_cancelled(void *data) {
    return zsharp_android_window_cancelled(data);
}

static void window_close(void *data) {
    ZSharpAndroidWindow *view = data;
    SDL_SetAtomicInt(&view->cancelled, 1);
}

static int window_quit(void *data, ZSharpApplicationQuitMode mode, char *error, size_t size) {
    if (mode != ZAPPLICATION_QUIT_REGULAR) {
        snprintf(error, size, "The Android player does not have an application tray.");
        return 0;
    }
    window_close(data);
    return 1;
}

static int window_wait(void *data, const char *duration, char *error, size_t size) {
    char *end;
    double milliseconds = strtod(duration, &end);
    if (end == duration || *end != '\0' || !isfinite(milliseconds) ||
        milliseconds < 0 || milliseconds > 604800000) {
        snprintf(error, size, "window wait must be between 0ms and 604800000ms");
        return 0;
    }
    Uint64 until = SDL_GetTicks() + (Uint64)ceil(milliseconds);
    while (!window_cancelled(data)) {
        Uint64 now = SDL_GetTicks();
        if (now >= until) break;
        SDL_Delay((Uint32)SDL_min(until - now, 10));
    }
    return 1;
}

static int window_set(void *data, const char *path, ZSharpWindowValueType type,
                      const char *text, ZSharpUIUnit unit, char *error, size_t size) {
    ZSharpAndroidWindow *view = data;
    ZSharpUIElement *element;
    ZSharpUIProperty *field;
    SDL_LockMutex(view->mutex);
    int ok = zsharp_window_model_set(view->program, path, type, text, unit, &element, &field, error, size);
    if (ok) {
        if (element->type == ZUI_TEXT_INPUT && strcmp(field->name, "focus") == 0 &&
            strcmp(value(element, "type", "text"), "text") == 0)
            view->focus = field->status_value ? (size_t)(element - view->program->window.elements) : SIZE_MAX;
        SDL_SetAtomicInt(&view->dirty, 1);
    }
    SDL_UnlockMutex(view->mutex);
    return ok;
}

static int window_get(void *data, const char *path, ZSharpWindowReadType *type,
                      char **text, char *error, size_t size) {
    ZSharpAndroidWindow *view = data;
    ZSharpUIElement *element;
    ZSharpWindowInputField field;
    *text = NULL;
    SDL_LockMutex(view->mutex);
    int ok = zsharp_window_model_resolve_input(view->program, path, &element, &field, error, size);
    if (ok) {
        const char *contents = value(element, element->type == ZUI_DROPDOWN ? "selected" : "contents", "");
        *type = field == ZWINDOW_INPUT_CONTENTS ? ZWINDOW_READ_TEXT : ZWINDOW_READ_NUMBER;
        if (field == ZWINDOW_INPUT_CONTENTS) *text = zsharp_copy_text(contents, strlen(contents));
        else {
            size_t total, lines, line, column;
            zsharp_window_text_metrics(contents, strlen(contents), &total, &lines, &line, &column);
            size_t number = field == ZWINDOW_INPUT_TOTAL_CHARACTERS ? total :
                field == ZWINDOW_INPUT_TOTAL_LINES ? lines : field == ZWINDOW_INPUT_CURRENT_LINE ? line : column;
            *text = zsharp_window_copy_size(number);
        }
        ok = *text != NULL;
        if (!ok) snprintf(error, size, "out of memory");
    }
    SDL_UnlockMutex(view->mutex);
    return ok;
}

static int invoke_target(ZSharpAndroidWindow *view, const char *target) {
    if (target == NULL || view->callback == NULL || zsharp_android_window_cancelled(view)) return 1;
    if (view->callback(view->callback_data, target, &view->runtime,
                       view->callback_error, sizeof(view->callback_error))) return 1;
    if (view->callback_error[0] == '\0') snprintf(view->callback_error, sizeof(view->callback_error),
                                                "A Z# window callback failed.");
    window_close(view);
    return 0;
}

static void set_input_value(ZSharpAndroidWindow *view, const ZSharpUIElement *element,
                            const char *field, const char *text) {
    char ignored[64];
    size_t length = strlen(element->name) + strlen(field) + 2;
    char *path = malloc(length);
    if (path == NULL) return;
    snprintf(path, length, "%s.%s", element->name, field);
    zsharp_window_model_set(view->program, path, ZWINDOW_VALUE_TEXT, text, ZUI_UNIT_NONE,
                            NULL, NULL, ignored, sizeof(ignored));
    free(path);
}

static char *target_copy(const ZSharpUIElement *element, const char *event) {
    const ZSharpUIProperty *target = property(element, event);
    if (target == NULL || target->type != ZUI_PROPERTY_CALLBACK || target->text_value == NULL ||
        target->text_value[0] == '\0') return NULL;
    return zsharp_copy_text(target->text_value, strlen(target->text_value));
}

int zsharp_android_window_tap(ZSharpAndroidWindow *view, float x, float y) {
    if (zsharp_android_window_cancelled(view) || !isfinite(x) || !isfinite(y)) return 0;
    ZSharpWindow *window = &view->program->window;
    SDL_FPoint point = {x, y};
    char *target = NULL;
    int handled = 0;
    SDL_LockMutex(view->mutex);
    if (view->dropdown != SIZE_MAX) {
        ZSharpUIElement *element = &window->elements[view->dropdown];
        const ZSharpUIProperty *options = property(element, "options");
        size_t count = options != NULL ? options->item_count : 0;
        for (size_t i = 0; i < count; ++i) {
            SDL_FRect row = dropdown_row(view, i, count);
            if (!SDL_PointInRectFloat(&point, &row)) continue;
            const char *option = options->items[i];
            if (strcmp(option, value(element, "selected", "")) != 0) {
                set_input_value(view, element, "selected", option);
                target = target_copy(element, "change");
            }
            handled = 1;
            break;
        }
        view->dropdown = SIZE_MAX;
    } else {
        view->focus = SIZE_MAX;
        for (size_t i = window->element_count; i > 0; --i) {
            size_t index = i - 1;
            ZSharpUIElement *element = &window->elements[index];
            if (!SDL_PointInRectFloat(&point, &view->clips[index])) continue;
            if (element->type == ZUI_TEXT_INPUT && strcmp(value(element, "type", "text"), "text") == 0)
                view->focus = index;
            else if (element->type == ZUI_DROPDOWN) view->dropdown = index;
            else if (element->type == ZUI_BUTTON || element->type == ZUI_IMAGE)
                target = target_copy(element, "left");
            else continue;
            handled = 1;
            break;
        }
    }
    SDL_SetAtomicInt(&view->dirty, 1);
    SDL_UnlockMutex(view->mutex);
    invoke_target(view, target);
    free(target);
    return handled;
}

static void destroy_view(ZSharpAndroidWindow *view) {
    if (view->textures != NULL) {
        for (size_t i = 0; i < view->program->window.element_count; ++i) texture_clear(&view->textures[i]);
    }
    SDL_DestroyMutex(view->mutex);
    free(view->textures);
    free(view->clips);
    free(view->rectangles);
    free(view);
}

ZSharpAndroidWindow *zsharp_android_window_open(
    ZSharpProgram *program, const char *project_root, ZSharpWindowCallback callback,
    void *user_data, char *error, size_t error_size) {
    if (!program->has_window) {
        snprintf(error, error_size, "The package has no window.");
        return NULL;
    }
    ZSharpAndroidWindow *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    view->program = program;
    view->root = project_root;
    view->focus = view->dropdown = SIZE_MAX;
    size_t count = program->window.element_count;
    for (size_t i = 0; i < count; ++i) {
        if (program->window.elements[i].type == ZUI_DESIGN) {
            view->design = &program->window.elements[i];
            break;
        }
    }
    if (view->design == NULL) {
        snprintf(error, error_size, "The packaged window has no design.");
        destroy_view(view);
        return NULL;
    }
    view->mutex = SDL_CreateMutex();
    view->rectangles = calloc(count, sizeof(*view->rectangles));
    view->clips = calloc(count, sizeof(*view->clips));
    view->textures = calloc(count, sizeof(*view->textures));
    if (view->mutex == NULL || view->rectangles == NULL || view->clips == NULL || view->textures == NULL) {
        snprintf(error, error_size, "could not allocate the window");
        destroy_view(view);
        return NULL;
    }
    view->callback = callback;
    view->callback_data = user_data;
    view->runtime = (ZSharpWindowRuntime){
        .state = view,
        .set_property = window_set,
        .get_property = window_get,
        .wait = window_wait,
        .is_cancelled = window_cancelled,
        .request_close = window_close,
        .request_quit = window_quit,
    };
    SDL_SetAtomicInt(&view->dirty, 1);
    if (!invoke_target(view, ZSHARP_WINDOW_PROJECT_STARTS)) {
        zsharp_android_window_close(view, error, error_size);
        return NULL;
    }
    return view;
}

int zsharp_android_window_close(ZSharpAndroidWindow *view, char *error, size_t error_size) {
    if (view == NULL) return 1;
    window_close(view);
    int ok = view->callback == NULL ||
        view->callback(view->callback_data, ZSHARP_WINDOW_TASKS_STOP, &view->runtime, error, error_size);
    if (view->callback_error[0] != '\0') {
        snprintf(error, error_size, "%s", view->callback_error);
        ok = 0;
    }
    destroy_view(view);
    return ok;
}

static char *append_input(const ZSharpUIElement *element, const char *extra, int backspace) {
    const char *text = value(element, "contents", "");
    const char *transform = value(element, "textTransform", "");
    const char *maximum = value(element, "maxLength", NULL);
    const ZSharpUIProperty *allowed = property(element, "allowedCharacters");
    size_t length = strlen(text), extra_length = strlen(extra);
    size_t limit = maximum == NULL ? SIZE_MAX : (size_t)strtoul(maximum, NULL, 10);
    enum { max_input_bytes = 1024 * 1024 };
    if (length > max_input_bytes || extra_length > max_input_bytes - length) return NULL;
    if (backspace && length > 0) {
        do { --length; } while (length > 0 && ((unsigned char)text[length] & 0xc0) == 0x80);
    }
    char *copy = malloc(length + extra_length + 1);
    if (copy == NULL) return NULL;
    memcpy(copy, text, length);
    size_t count, lines, line, column;
    zsharp_window_text_metrics(text, length, &count, &lines, &line, &column);
    for (size_t offset = 0; offset < extra_length && count < limit; ) {
        size_t bytes = 1;
        while (offset + bytes < extra_length && ((unsigned char)extra[offset + bytes] & 0xc0) == 0x80)
            ++bytes;
        if (allowed == NULL) {
            memcpy(copy + length, extra + offset, bytes);
        } else {
            int found = 0;
            for (size_t i = 0; i < allowed->item_count; ++i) {
                const char *item = allowed->items[i];
                if (strlen(item) != bytes) continue;
                if (memcmp(item, extra + offset, bytes) == 0 ||
                    (bytes == 1 && tolower((unsigned char)item[0]) == tolower((unsigned char)extra[offset]))) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                offset += bytes;
                continue;
            }
            memcpy(copy + length, extra + offset, bytes);
        }
        if (bytes == 1 && strcmp(transform, "uppercase") == 0)
            copy[length] = (char)toupper((unsigned char)copy[length]);
        if (bytes == 1 && strcmp(transform, "lowercase") == 0)
            copy[length] = (char)tolower((unsigned char)copy[length]);
        length += bytes;
        offset += bytes;
        ++count;
    }
    copy[length] = '\0';
    return copy;
}

int zsharp_android_window_has_text_focus(ZSharpAndroidWindow *view) {
    SDL_LockMutex(view->mutex);
    int focus = view->focus != SIZE_MAX;
    SDL_UnlockMutex(view->mutex);
    return focus;
}

void zsharp_android_window_key(ZSharpAndroidWindow *view, const char *text, SDL_Keycode key) {
    char *target = NULL;
    SDL_LockMutex(view->mutex);
    if (view->focus != SIZE_MAX) {
        ZSharpUIElement *element = &view->program->window.elements[view->focus];
        const ZSharpUIProperty *multiline = property(element, "multiline");
        int enter = key == SDLK_RETURN || key == SDLK_KP_ENTER;
        if (enter && (multiline == NULL || !multiline->status_value)) {
            target = target_copy(element, "submit");
            view->focus = SIZE_MAX;
        } else {
            char *contents = append_input(element, enter ? "\n" : (text == NULL ? "" : text),
                                          key == SDLK_BACKSPACE);
            if (contents != NULL) {
                set_input_value(view, element, "contents", contents);
                free(contents);
            }
        }
        SDL_SetAtomicInt(&view->dirty, 1);
    }
    SDL_UnlockMutex(view->mutex);
    invoke_target(view, target);
    free(target);
}

#ifdef ZSHARP_ANDROID_OPENXR
int zsharp_android_window_run_xr(ZSharpProgram *program, const char *project_root,
                                 ZSharpWindowCallback callback, void *user_data,
                                 char *error, size_t error_size);

int zsharp_window_run(ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size) {
    return zsharp_android_window_run_xr(program, project_root, callback, user_data, error, error_size);
}
#else
static void window_back(ZSharpAndroidWindow *view) {
    SDL_LockMutex(view->mutex);
    if (view->focus != SIZE_MAX || view->dropdown != SIZE_MAX) {
        view->focus = view->dropdown = SIZE_MAX;
        SDL_SetAtomicInt(&view->dirty, 1);
    } else window_close(view);
    SDL_UnlockMutex(view->mutex);
}

static void sync_text_input(ZSharpAndroidWindow *view, SDL_Window *window) {
    int focus = zsharp_android_window_has_text_focus(view);
    if (focus && !SDL_TextInputActive(window)) SDL_StartTextInput(window);
    if (!focus && SDL_TextInputActive(window)) SDL_StopTextInput(window);
}

static SDL_Rect window_display_area(SDL_Window *window, int width, int height) {
    SDL_Rect safe, output = {0, 0, width, height};
    int window_width, window_height;
    if (!SDL_GetWindowSize(window, &window_width, &window_height) ||
        window_width < 1 || window_height < 1 ||
        !SDL_GetWindowSafeArea(window, &safe)) return output;
    double scale_x = (double)width / window_width, scale_y = (double)height / window_height;
    SDL_Rect safe_pixels = {
        (int)ceil(safe.x * scale_x), (int)ceil(safe.y * scale_y),
        (int)floor(safe.w * scale_x), (int)floor(safe.h * scale_y),
    };
    SDL_Rect visible;
    return SDL_GetRectIntersection(&safe_pixels, &output, &visible) ? visible : output;
}

int zsharp_window_run(ZSharpProgram *program, const char *project_root,
                      ZSharpWindowCallback callback, void *user_data,
                      char *error, size_t error_size) {
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        snprintf(error, error_size, "could not initialize the phone window (%s)", SDL_GetError());
        return 0;
    }
    SDL_Window *window = SDL_CreateWindow(program->window.name, 360, 640,
                                          SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE);
    SDL_Renderer *renderer = window != NULL ? SDL_CreateRenderer(window, NULL) : NULL;
    ZSharpAndroidWindow *view = NULL;
    int ok = renderer != NULL;
    if (!ok) snprintf(error, error_size, "could not open the phone window (%s)", SDL_GetError());
    if (ok) {
        view = zsharp_android_window_open(program, project_root, callback, user_data, error, error_size);
        ok = view != NULL;
    }
    int redraw = 1, pressed = 0, width = 0, height = 0;
    float press_x = 0, press_y = 0;
    while (ok && !zsharp_android_window_cancelled(view)) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, redraw ? 0 : 16)) {
            do {
                switch (event.type) {
                    case SDL_EVENT_QUIT:
                    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    case SDL_EVENT_TERMINATING:
                        window_close(view);
                        break;
                    case SDL_EVENT_WINDOW_EXPOSED:
                    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
                    case SDL_EVENT_DID_ENTER_FOREGROUND:
                        redraw = 1;
                        break;
                    case SDL_EVENT_MOUSE_BUTTON_DOWN:
                        if (event.button.button == SDL_BUTTON_LEFT &&
                            SDL_ConvertEventToRenderCoordinates(renderer, &event)) {
                            pressed = 1;
                            press_x = event.button.x;
                            press_y = event.button.y;
                        }
                        break;
                    case SDL_EVENT_MOUSE_BUTTON_UP:
                        if (pressed && event.button.button == SDL_BUTTON_LEFT &&
                            SDL_ConvertEventToRenderCoordinates(renderer, &event)) {
                            float distance = hypotf(event.button.x - press_x, event.button.y - press_y);
                            if (distance <= fmaxf(16, 18 * SDL_GetWindowDisplayScale(window)))
                                zsharp_android_window_tap(view, event.button.x, event.button.y);
                        }
                        pressed = 0;
                        break;
                    case SDL_EVENT_TEXT_INPUT:
                        zsharp_android_window_key(view, event.text.text, 0);
                        break;
                    case SDL_EVENT_KEY_DOWN:
                        if (event.key.key == SDLK_AC_BACK || event.key.key == SDLK_ESCAPE) window_back(view);
                        else if (event.key.key == SDLK_BACKSPACE || event.key.key == SDLK_RETURN ||
                                 event.key.key == SDLK_KP_ENTER)
                            zsharp_android_window_key(view, NULL, event.key.key);
                        break;
                    default: break;
                }
            } while (!zsharp_android_window_cancelled(view) && SDL_PollEvent(&event));
        }
        if (zsharp_android_window_cancelled(view)) break;
        sync_text_input(view, window);
        if (!SDL_GetCurrentRenderOutputSize(renderer, &width, &height) || width < 1 || height < 1) {
            redraw = 0;
            continue;
        }
        if (redraw || zsharp_android_window_dirty(view)) {
            SDL_Rect visible = window_display_area(window, width, height);
            SDL_SetRenderViewport(renderer, NULL);
            SDL_SetRenderClipRect(renderer, NULL);
            render_color(renderer, 0xff182131);
            SDL_RenderClear(renderer);
            SDL_SetRenderViewport(renderer, &visible);
            ok = zsharp_android_window_draw(view, renderer, visible.w, visible.h,
                                            fmaxf(1, SDL_GetWindowDisplayScale(window)));
            if (!ok) snprintf(error, error_size, "could not lay out the packaged window");
            else if (SDL_RenderPresent(renderer)) {
#ifdef ZSHARP_PLAYER_ONLY
                zsharp_player_report_ready();
#endif
            }
            redraw = 0;
        }
    }
    if (view != NULL && !zsharp_android_window_close(view, error, error_size)) ok = 0;
    if (window != NULL && SDL_TextInputActive(window)) SDL_StopTextInput(window);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return ok;
}
#endif
