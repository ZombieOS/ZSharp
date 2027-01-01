#ifndef ZSHARP_WINDOW_ANDROID_H
#define ZSHARP_WINDOW_ANDROID_H

#include "window/window.h"
#include <SDL3/SDL.h>

typedef struct ZSharpAndroidWindow ZSharpAndroidWindow;

/* Open, draw, dispatch input, and close the view from one SDL event thread.
 * Script callbacks may use the runtime from their own worker threads. */
ZSharpAndroidWindow *zsharp_android_window_open(
    ZSharpProgram *program, const char *project_root, ZSharpWindowCallback callback,
    void *user_data, char *error, size_t error_size);
int zsharp_android_window_draw(ZSharpAndroidWindow *view, SDL_Renderer *renderer,
                               int width, int height, float scale);
int zsharp_android_window_dirty(ZSharpAndroidWindow *view);
int zsharp_android_window_tap(ZSharpAndroidWindow *view, float x, float y);
int zsharp_android_window_has_text_focus(ZSharpAndroidWindow *view);
void zsharp_android_window_key(ZSharpAndroidWindow *view, const char *text, SDL_Keycode key);
int zsharp_android_window_cancelled(ZSharpAndroidWindow *view);
int zsharp_android_window_close(ZSharpAndroidWindow *view, char *error, size_t error_size);

#endif
