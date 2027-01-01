#include "xr_gles.h"
#include "xr/xr_ui.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BATCH_TRIANGLES = 128 };

typedef struct Vertex {
    float position[3];
    float uv[2];
    float color[4];
} Vertex;

typedef struct Texture {
    const void *key;
    GLuint handle;
} Texture;

struct ZSharpXRGles {
    EGLDisplay display;
    EGLConfig config;
    EGLSurface surface;
    EGLContext context;
    GLuint program, framebuffer, depth, buffer, vao, white;
    unsigned depth_width, depth_height;
    GLint rig, yaw, position, orientation, frustum;
    ZSharpGameWorldTriangle *triangles;
    size_t count, capacity;
    Texture *textures;
    size_t texture_count, texture_capacity;
    Vertex batch[3 * BATCH_TRIANGLES];
};

static const char vertex_shader[] =
    "#version 300 es\n"
    "layout(location=0) in vec3 vertex;\n"
    "layout(location=1) in vec2 texcoord;\n"
    "layout(location=2) in vec4 tint;\n"
    "uniform vec3 rig, eye;\n"
    "uniform vec2 yaw;\n"
    "uniform vec4 inverse_orientation, frustum;\n"
    "out vec2 uv;\n"
    "out vec4 color;\n"
    "void main() {\n"
    "  vec3 p = vertex - rig;\n"
    "  p = vec3(yaw.x*p.x-yaw.y*p.z, p.y, yaw.y*p.x+yaw.x*p.z) - eye;\n"
    "  vec3 q = inverse_orientation.xyz;\n"
    "  p += 2.0 * cross(q, cross(q, p) + inverse_orientation.w*p);\n"
    "  const float near_z = 0.035, far_z = 2000.0;\n"
    "  gl_Position = vec4(p.x*frustum.x + p.z*frustum.z,\n"
    "                     p.y*frustum.y + p.z*frustum.w,\n"
    "                     -(far_z+near_z)*p.z/(far_z-near_z)\n"
    "                     -2.0*near_z*far_z/(far_z-near_z), -p.z);\n"
    "  uv = texcoord;\n"
    "  color = tint;\n"
    "}\n";

static const char fragment_shader[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform sampler2D material;\n"
    "in vec2 uv;\n"
    "in vec4 color;\n"
    "out vec4 pixel;\n"
    "void main() {\n"
    "  pixel = color * texture(material, uv);\n"
    "  if (pixel.a <= 0.01) discard;\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *source, char *error, size_t cap) {
    GLuint shader = glCreateShader(type);
    GLint compiled = GL_FALSE;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) return shader;
    char reason[256] = {0};
    glGetShaderInfoLog(shader, sizeof(reason), NULL, reason);
    snprintf(error, cap, "Could not compile the OpenGL ES player shader: %s", reason);
    glDeleteShader(shader);
    return 0;
}

static int setup_program(ZSharpXRGles *graphics, char *error, size_t cap) {
    GLint linked = GL_FALSE;
    GLuint vertex = compile_shader(GL_VERTEX_SHADER, vertex_shader, error, cap);
    if (!vertex) return 0;
    GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_shader, error, cap);
    if (!fragment) {
        glDeleteShader(vertex);
        return 0;
    }
    graphics->program = glCreateProgram();
    glAttachShader(graphics->program, vertex);
    glAttachShader(graphics->program, fragment);
    glLinkProgram(graphics->program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    glGetProgramiv(graphics->program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        char reason[256] = {0};
        glGetProgramInfoLog(graphics->program, sizeof(reason), NULL, reason);
        snprintf(error, cap, "Could not link the OpenGL ES player shader: %s", reason);
        return 0;
    }
    glUseProgram(graphics->program);
    glUniform1i(glGetUniformLocation(graphics->program, "material"), 0);
    graphics->rig = glGetUniformLocation(graphics->program, "rig");
    graphics->yaw = glGetUniformLocation(graphics->program, "yaw");
    graphics->position = glGetUniformLocation(graphics->program, "eye");
    graphics->orientation = glGetUniformLocation(graphics->program, "inverse_orientation");
    graphics->frustum = glGetUniformLocation(graphics->program, "frustum");
    return 1;
}

static GLuint upload_texture(int width, int height, int pitch, const unsigned char *pixels) {
    GLuint texture = 0;
    if (pitch <= 0 || pitch % 4 != 0 || pitch / 4 < width) return 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    if (glGetError() == GL_NO_ERROR) return texture;
    glDeleteTextures(1, &texture);
    return 0;
}

ZSharpXRGles *zsharp_xr_gles_create(XrVersion min_version, char *error, size_t cap) {
    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE
    };
    const EGLint pbuffer_attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    static const unsigned char white[] = {255, 255, 255, 255};
    ZSharpXRGles *graphics = calloc(1, sizeof(*graphics));
    if (!graphics) {
        snprintf(error, cap, "Out of memory creating the VR renderer");
        return NULL;
    }

    EGLint count = 0;
    graphics->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (graphics->display == EGL_NO_DISPLAY ||
        !eglInitialize(graphics->display, NULL, NULL) ||
        !eglBindAPI(EGL_OPENGL_ES_API) ||
        !eglChooseConfig(graphics->display, config_attributes, &graphics->config, 1, &count) ||
        count == 0) goto egl_error;
    graphics->context = eglCreateContext(graphics->display, graphics->config,
                                         EGL_NO_CONTEXT, context_attributes);
    graphics->surface = eglCreatePbufferSurface(graphics->display, graphics->config,
                                               pbuffer_attributes);
    if (graphics->context == EGL_NO_CONTEXT || graphics->surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(graphics->display, graphics->surface, graphics->surface,
                        graphics->context)) goto egl_error;

    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    const XrVersion available = XR_MAKE_VERSION(major, minor, 0);
    if (major < 3 || available < min_version) {
        snprintf(error, cap, "OpenGL ES %d.%d is below the required version", major, minor);
        goto failed;
    }
    if (!setup_program(graphics, error, cap)) goto failed;
    glGenFramebuffers(1, &graphics->framebuffer);
    glGenRenderbuffers(1, &graphics->depth);
    glGenBuffers(1, &graphics->buffer);
    glGenVertexArrays(1, &graphics->vao);
    glBindVertexArray(graphics->vao);
    glBindBuffer(GL_ARRAY_BUFFER, graphics->buffer);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, position));
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, uv));
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void *)offsetof(Vertex, color));
    graphics->white = upload_texture(1, 1, 4, white);
    if (graphics->white != 0) return graphics;
    snprintf(error, cap, "Could not initialize the OpenGL ES player resources");
    goto failed;

egl_error:
    snprintf(error, cap, "Could not initialize EGL (0x%x)", eglGetError());
failed:
    zsharp_xr_gles_destroy(graphics);
    return NULL;
}

XrGraphicsBindingOpenGLESAndroidKHR zsharp_xr_gles_binding(const ZSharpXRGles *graphics) {
    return (XrGraphicsBindingOpenGLESAndroidKHR){
        .type = XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR,
        .display = graphics->display, .config = graphics->config, .context = graphics->context
    };
}

int zsharp_xr_gles_collect(void *context, const ZSharpGameWorldTriangle *triangle) {
    ZSharpXRGles *graphics = context;
    if (graphics->count == graphics->capacity) {
        if (graphics->capacity > SIZE_MAX / 2 / sizeof(*triangle)) return 0;
        size_t capacity = graphics->capacity ? 2 * graphics->capacity : 128;
        ZSharpGameWorldTriangle *triangles = realloc(graphics->triangles, capacity * sizeof(*triangles));
        if (!triangles) return 0;
        graphics->triangles = triangles;
        graphics->capacity = capacity;
    }
    graphics->triangles[graphics->count++] = *triangle;
    return 1;
}

void zsharp_xr_gles_clear_scene(ZSharpXRGles *graphics) {
    graphics->count = 0;
}

static GLuint triangle_texture(ZSharpXRGles *graphics, const ZSharpGameWorldTriangle *triangle) {
    if (!triangle->texture_key || !triangle->pixels) return graphics->white;
    for (size_t i = 0; i < graphics->texture_count; i++) {
        if (graphics->textures[i].key == triangle->texture_key)
            return graphics->textures[i].handle;
    }
    if (graphics->texture_count == graphics->texture_capacity) {
        if (graphics->texture_capacity > SIZE_MAX / 2 / sizeof(Texture)) return 0;
        size_t capacity = graphics->texture_capacity ? 2 * graphics->texture_capacity : 16;
        Texture *textures = realloc(graphics->textures, capacity * sizeof(*textures));
        if (!textures) return 0;
        graphics->textures = textures;
        graphics->texture_capacity = capacity;
    }
    GLuint handle = upload_texture(triangle->texture_width, triangle->texture_height,
                                   triangle->texture_pitch, triangle->pixels);
    if (handle)
        graphics->textures[graphics->texture_count++] = (Texture){triangle->texture_key, handle};
    return handle;
}

static void draw_batch(const ZSharpXRGles *graphics, GLuint texture, GLsizei count) {
    glBindTexture(GL_TEXTURE_2D, texture);
    glBufferData(GL_ARRAY_BUFFER, count * sizeof(Vertex), graphics->batch, GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, count);
}

static int draw_triangles(ZSharpXRGles *graphics, int transparent) {
    GLuint bound = 0;
    GLsizei count = 0;
    glDepthMask(transparent ? GL_FALSE : GL_TRUE);
    for (size_t i = 0; i < graphics->count; i++) {
        const ZSharpGameWorldTriangle *triangle = &graphics->triangles[i];
        if ((triangle->color[3] < 0.999f) != transparent) continue;
        GLuint texture = triangle_texture(graphics, triangle);
        if (!texture) return 0;
        if (count && (bound != texture || count == 3 * BATCH_TRIANGLES)) {
            draw_batch(graphics, bound, count);
            count = 0;
        }
        bound = texture;
        for (int vertex = 0; vertex < 3; vertex++) {
            Vertex *dest = &graphics->batch[count++];
            memcpy(dest->position, triangle->points[vertex], sizeof(dest->position));
            memcpy(dest->uv, triangle->uv[vertex], sizeof(dest->uv));
            memcpy(dest->color, triangle->color, sizeof(dest->color));
        }
    }
    if (count) draw_batch(graphics, bound, count);
    return 1;
}

int zsharp_xr_gles_draw(ZSharpXRGles *graphics, GLuint color,
                       unsigned width, unsigned height, const XrView *view,
                       const ZSharpXRState *state, unsigned background, char *error, size_t cap) {
    float left = tanf(view->fov.angleLeft), right = tanf(view->fov.angleRight);
    float down = tanf(view->fov.angleDown), up = tanf(view->fov.angleUp);
    const XrVector3f position = view->pose.position;
    const XrQuaternionf orientation = view->pose.orientation;
    const float yaw = state->rig_rotation[1] * 0.017453292519943295f;

    glBindFramebuffer(GL_FRAMEBUFFER, graphics->framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    /* Depth is internal to the renderer and cleared for each eye. */
    glBindRenderbuffer(GL_RENDERBUFFER, graphics->depth);
    if (graphics->depth_width != width || graphics->depth_height != height) {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        graphics->depth_width = width;
        graphics->depth_height = height;
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, graphics->depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        snprintf(error, cap, "The headset returned an incomplete eye framebuffer");
        return 0;
    }

    glViewport(0, 0, width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(((background >> 16) & 255) / 255.f, ((background >> 8) & 255) / 255.f,
                 (background & 255) / 255.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(graphics->program);
    glUniform3fv(graphics->rig, 1, state->rig_position);
    glUniform2f(graphics->yaw, cosf(yaw), sinf(yaw));
    glUniform3f(graphics->position, position.x, position.y, position.z);
    glUniform4f(graphics->orientation, -orientation.x, -orientation.y, -orientation.z, orientation.w);
    glUniform4f(graphics->frustum, 2.f / (right-left), 2.f / (up-down),
                (right+left) / (right-left), (up+down) / (up-down));
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(graphics->vao);
    glBindBuffer(GL_ARRAY_BUFFER, graphics->buffer);
    int drawn = draw_triangles(graphics, 0) && draw_triangles(graphics, 1);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glFlush();
    if (drawn && glGetError() == GL_NO_ERROR) return 1;
    snprintf(error, cap, "OpenGL ES failed to draw the headset scene");
    return 0;
}

static float dot(const float a[3], const float b[3]) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

static void cross(const float a[3], const float b[3], float result[3]) {
    result[0] = a[1]*b[2] - a[2]*b[1];
    result[1] = a[2]*b[0] - a[0]*b[2];
    result[2] = a[0]*b[1] - a[1]*b[0];
}

static float ray_depth(const ZSharpGameWorldTriangle *triangle, const ZSharpXRUIRay *ray,
                       size_t button, float limit) {
    if ((button && triangle->ui_button_id == button) || triangle->color[3] < .5f) return limit;
    float edge_a[3], edge_b[3], origin[3], p[3], q[3];
    for (int axis = 0; axis < 3; axis++) {
        edge_a[axis] = triangle->points[1][axis] - triangle->points[0][axis];
        edge_b[axis] = triangle->points[2][axis] - triangle->points[0][axis];
        origin[axis] = ray->origin[axis] - triangle->points[0][axis];
    }
    cross(ray->direction, edge_b, p);
    float determinant = dot(edge_a, p);
    if (!isfinite(determinant) || fabsf(determinant) < 1e-9f) return limit;
    float u = dot(origin, p) / determinant;
    if (u < 0 || u > 1) return limit;
    cross(origin, edge_a, q);
    float v = dot(ray->direction, q) / determinant;
    if (v < 0 || v + u > 1) return limit;
    float distance = dot(edge_b, q) / determinant;
    if (!isfinite(distance) || distance < 0 || distance >= limit) return limit;
    if (!triangle->pixels || triangle->texture_width <= 0 || triangle->texture_height <= 0 ||
        triangle->texture_pitch / 4 < triangle->texture_width) return distance;

    float uv[2];
    for (int axis = 0; axis < 2; axis++) {
        float interpolated = (1 - u - v)*triangle->uv[0][axis] +
                             u*triangle->uv[1][axis] + v*triangle->uv[2][axis];
        if (!isfinite(interpolated)) return distance;
        uv[axis] = fminf(1, fmaxf(0, interpolated));
    }
    unsigned x = (unsigned)(uv[0] * (triangle->texture_width - 1) + .5f);
    unsigned y = (unsigned)(uv[1] * (triangle->texture_height - 1) + .5f);
    unsigned char alpha = triangle->pixels[(size_t)y * triangle->texture_pitch + (size_t)x*4 + 3];
    return triangle->color[3] * alpha >= 127.5f ? distance : limit;
}

static size_t pick_button(const ZSharpXRGles *graphics, const ZSharpGameRenderFrame *frame,
                          const ZSharpXRUIRay *ray, float *endpoint) {
    ZSharpXRUIHit hit = {0};
    for (size_t i = 0; i < frame->object_count; i++) {
        if (frame->objects[i].shape != ZGAME_SHAPE_BUTTON) continue;
        ZSharpGameRenderObject button = frame->objects[i];
        if (button.model_index) {
            button.scale_x = button.ui_base_scale_x;
            button.scale_y = button.ui_base_scale_y;
        }
        ZSharpXRUIHit candidate;
        if (zsharp_xr_ui_hit_button(ray, &button, &candidate) &&
            (!hit.render_id || candidate.distance < hit.distance ||
             (candidate.distance == hit.distance && candidate.render_id < hit.render_id)))
            hit = candidate;
    }
    float distance = hit.render_id ? hit.distance : ray->max_distance;
    for (size_t i = 0; i < graphics->count; i++) {
        distance = ray_depth(&graphics->triangles[i], ray, hit.render_id, distance);
    }
    *endpoint = distance;
    return distance < hit.distance ? 0 : hit.render_id;
}

static int add_pointer(ZSharpXRGles *graphics, const ZSharpXRUIRay *ray,
                       float distance, int highlighted) {
    const float width = .0018f;
    float horizontal[3] = {-ray->direction[2], 0.f, ray->direction[0]};
    float length = hypotf(horizontal[0], horizontal[2]);
    if (length > .001f) {
        horizontal[0] /= length;
        horizontal[2] /= length;
    } else {
        horizontal[0] = 1.f;
        horizontal[2] = 0.f;
    }
    float directions[2][3];
    memcpy(directions[0], horizontal, sizeof(horizontal));
    cross(ray->direction, horizontal, directions[1]);
    distance = fmaxf(0.f, distance - .0015f);
    const int corner[2][3] = {{0, 1, 2}, {0, 2, 3}};
    for (int strip = 0; strip < 2; strip++) {
        float points[4][3];
        for (int axis = 0; axis < 3; axis++) {
            float origin = ray->origin[axis];
            float end = origin + ray->direction[axis] * distance;
            float offset = directions[strip][axis] * width;
            points[0][axis] = origin - offset;
            points[1][axis] = origin + offset;
            points[2][axis] = end + offset;
            points[3][axis] = end - offset;
        }
        for (int triangle = 0; triangle < 2; triangle++) {
            ZSharpGameWorldTriangle laser = {.color = {
                highlighted ? 1.f : .35f, highlighted ? .95f : .75f, highlighted ? .45f : 1.f, 1.f
            }};
            for (int point = 0; point < 3; point++)
                memcpy(laser.points[point], points[corner[triangle][point]], sizeof(laser.points[point]));
            if (!zsharp_xr_gles_collect(graphics, &laser)) return 0;
        }
    }
    return 1;
}

int zsharp_xr_gles_point(ZSharpXRGles *graphics, const ZSharpGameRenderFrame *frame,
                         const ZSharpXRState *state, size_t hover[2], char *error, size_t cap) {
    if (!state->focused) return 1;
    size_t index = 0;
    for (; index < frame->object_count; index++) {
        const ZSharpGameRenderObject *object = &frame->objects[index];
        if (object->shape == ZGAME_SHAPE_BUTTON && object->visible && object->opacity > 0) break;
    }
    if (index == frame->object_count) return 1;
    ZSharpXRUIRay rays[2] = {0};
    int valid[2];
    float endpoints[2];
    for (int hand = 0; hand < 2; hand++) {
        const ZSharpXRHand *input = &state->hands[hand];
        valid[hand] = input->aim_tracked && zsharp_xr_ui_ray_from_pose(&rays[hand],
            input->aim_position, input->aim_orientation, state->rig_position,
            state->rig_rotation[1], 10.f);
        if (valid[hand]) hover[hand] = pick_button(graphics, frame, &rays[hand], &endpoints[hand]);
    }
    for (int hand = 0; hand < 2; hand++) {
        if (valid[hand] && !add_pointer(graphics, &rays[hand], endpoints[hand], hover[hand] != 0)) {
            snprintf(error, cap, "Out of memory adding the controller pointer");
            return 0;
        }
    }
    return 1;
}

void zsharp_xr_gles_destroy(ZSharpXRGles *graphics) {
    if (!graphics) return;
    if (graphics->display != EGL_NO_DISPLAY) {
        if (graphics->context != EGL_NO_CONTEXT && graphics->surface != EGL_NO_SURFACE &&
            eglMakeCurrent(graphics->display, graphics->surface, graphics->surface, graphics->context)) {
            for (size_t i = 0; i < graphics->texture_count; i++)
                glDeleteTextures(1, &graphics->textures[i].handle);
            glDeleteTextures(1, &graphics->white);
            glDeleteVertexArrays(1, &graphics->vao);
            glDeleteBuffers(1, &graphics->buffer);
            glDeleteRenderbuffers(1, &graphics->depth);
            glDeleteFramebuffers(1, &graphics->framebuffer);
            glDeleteProgram(graphics->program);
            eglMakeCurrent(graphics->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
        if (graphics->surface != EGL_NO_SURFACE) eglDestroySurface(graphics->display, graphics->surface);
        if (graphics->context != EGL_NO_CONTEXT) eglDestroyContext(graphics->display, graphics->context);
        eglTerminate(graphics->display);
    }
    free(graphics->textures);
    free(graphics->triangles);
    free(graphics);
}
