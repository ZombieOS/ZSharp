#ifndef ZSHARP_ANDROID_XR_GLES_H
#define ZSHARP_ANDROID_XR_GLES_H

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include "xr/game_xr.h"

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <jni.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

typedef struct ZSharpXRGles ZSharpXRGles;

ZSharpXRGles *zsharp_xr_gles_create(XrVersion min_version, char *error, size_t capacity);
XrGraphicsBindingOpenGLESAndroidKHR zsharp_xr_gles_binding(const ZSharpXRGles *);
int zsharp_xr_gles_collect(void *, const ZSharpGameWorldTriangle *);
void zsharp_xr_gles_clear_scene(ZSharpXRGles *);
int zsharp_xr_gles_draw(ZSharpXRGles *, GLuint color,
                       unsigned width, unsigned height, const XrView *,
                       const ZSharpXRState *, unsigned background, char *, size_t);
int zsharp_xr_gles_point(ZSharpXRGles *, const ZSharpGameRenderFrame *,
                         const ZSharpXRState *, size_t hover[2], char *, size_t);
void zsharp_xr_gles_destroy(ZSharpXRGles *);

#endif
