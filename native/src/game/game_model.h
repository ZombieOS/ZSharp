#ifndef ZSHARP_GAME_MODEL_H
#define ZSHARP_GAME_MODEL_H

#include "game_vulkan.h"
#include "game_animation.h"
#include "game_navigation.h"
#include "game_spring.h"
#include "window/window.h"
#include "window/style_transition.h"

#include <stddef.h>
#include <stdint.h>

typedef enum ZSharpGameBodyType {
    ZGAME_BODY_STATIC = 1,
    ZGAME_BODY_DYNAMIC = 2,
    ZGAME_BODY_KINEMATIC = 3
} ZSharpGameBodyType;

typedef enum ZSharpGameColliderType {
    ZGAME_COLLIDER_NONE = 0,
    ZGAME_COLLIDER_BOX = 1,
    ZGAME_COLLIDER_CIRCLE = 2,
    ZGAME_COLLIDER_SPHERE = 3,
    ZGAME_COLLIDER_CAPSULE = 4,
    ZGAME_COLLIDER_MESH = 5
} ZSharpGameColliderType;

typedef enum ZSharpGameKey {
    ZGAME_KEY_A = 0,
    ZGAME_KEY_B, ZGAME_KEY_C, ZGAME_KEY_D, ZGAME_KEY_E, ZGAME_KEY_F,
    ZGAME_KEY_G, ZGAME_KEY_H, ZGAME_KEY_I, ZGAME_KEY_J, ZGAME_KEY_K,
    ZGAME_KEY_L, ZGAME_KEY_M, ZGAME_KEY_N, ZGAME_KEY_O, ZGAME_KEY_P,
    ZGAME_KEY_Q, ZGAME_KEY_R, ZGAME_KEY_S, ZGAME_KEY_T, ZGAME_KEY_U,
    ZGAME_KEY_V, ZGAME_KEY_W, ZGAME_KEY_X, ZGAME_KEY_Y, ZGAME_KEY_Z,
    ZGAME_KEY_0, ZGAME_KEY_1, ZGAME_KEY_2, ZGAME_KEY_3, ZGAME_KEY_4,
    ZGAME_KEY_5, ZGAME_KEY_6, ZGAME_KEY_7, ZGAME_KEY_8, ZGAME_KEY_9,
    ZGAME_KEY_LARROW, ZGAME_KEY_RARROW, ZGAME_KEY_UARROW,
    ZGAME_KEY_DARROW,
    ZGAME_KEY_FN1, ZGAME_KEY_FN2, ZGAME_KEY_FN3, ZGAME_KEY_FN4,
    ZGAME_KEY_FN5, ZGAME_KEY_FN6, ZGAME_KEY_FN7, ZGAME_KEY_FN8,
    ZGAME_KEY_FN9, ZGAME_KEY_FN10, ZGAME_KEY_FN11, ZGAME_KEY_FN12,
    ZGAME_KEY_FN13, ZGAME_KEY_FN14, ZGAME_KEY_FN15, ZGAME_KEY_FN16,
    ZGAME_KEY_FN17, ZGAME_KEY_FN18, ZGAME_KEY_FN19, ZGAME_KEY_FN20,
    ZGAME_KEY_FN21, ZGAME_KEY_FN22, ZGAME_KEY_FN23, ZGAME_KEY_FN24,
    ZGAME_KEY_SPACE, ZGAME_KEY_ENTER, ZGAME_KEY_ESCAPE, ZGAME_KEY_TAB,
    ZGAME_KEY_BACKSPACE, ZGAME_KEY_LSHIFT, ZGAME_KEY_RSHIFT,
    ZGAME_KEY_LCTRL, ZGAME_KEY_RCTRL, ZGAME_KEY_LALT, ZGAME_KEY_RALT,
    ZGAME_KEY_COUNT
} ZSharpGameKey;

typedef struct ZSharpGameScene {
    char *name;
    char *title;
    char *icon;
    char *source_file;
    unsigned background;
    float gravity_x;
    float gravity_y;
    float gravity_z;
    float camera_x;
    float camera_y;
    float camera_z;
    float camera_rotation_x;
    float camera_rotation_y;
    float camera_rotation_z;
    float camera_fov;
} ZSharpGameScene;

typedef enum {
    ZGAME_ATTR_TEXT,
    ZGAME_ATTR_ALIVE,
    ZGAME_ATTR_DEAD
} ZSharpPlacementAttrType;

typedef struct ZSharpPlacementAttr {
    char *name;
    char *value;
    ZSharpPlacementAttrType type;
} ZSharpPlacementAttr;

typedef struct ZSharpPlacementSource {
    char *script; /* Resolved source path after the model loads. */
    char *relative_script; /* Project-relative source path, with '/' separators. */
} ZSharpPlacementSource;

typedef struct ZSharpPlacementScript {
    ZSharpPlacementSource *sources;
    size_t source_count;
    ZSharpPlacementAttr *attrs;
    size_t attr_count;
} ZSharpPlacementScript;

typedef struct ZSharpGameObject {
    char *name;
    char *display_name;
    char *instance_id;
    ZSharpPlacementScript *script;
    uint64_t placement_generation;
    char *source_file;
    char *scene;
    ZSharpGameShape shape;
    unsigned hover_color;
    int transparent_background;
    float font_size;
    int hover_color_explicit;
    unsigned focus_color;
    int focus_color_explicit;
    /* State-only styles affect rendering, never collider dimensions. */
    float hover_opacity, focus_opacity;
    float hover_scale_x, hover_scale_y, focus_scale_x, focus_scale_y;
    unsigned hover_style_mask, focus_style_mask;
    double style_transition_duration;
    int style_transition_easing;
    ZSharpStyleTween style_tween;
    double style_output[6];
    int event_defined;
    char *click_left;
    char *click_right;
    ZSharpGameBodyType body;
    ZSharpGameColliderType collider;
    float x;
    float y;
    float z;
    float spawn_x;
    float spawn_y;
    float spawn_z;
    float width;
    float height;
    float depth;
    int width_explicit;
    int height_explicit;
    int depth_explicit;
    float rotation;
    float rotation_x;
    float rotation_y;
    float rotation_z;
    float scale_x;
    float scale_y;
    float scale_z;
    float velocity_x;
    float velocity_y;
    float velocity_z;
    float motion_x;
    float motion_y;
    float motion_z;
    float pending_motion_x, pending_motion_y, pending_motion_z;
    const struct ZSharpGameObject *ground_support;
    float mass;
    float gravity_scale;
    float restitution;
    float friction;
    unsigned color;
    float opacity;
    float roughness;
    float emissive;
    float metallic;
    int light_type;
    float light_intensity;
    float light_range;
    float light_angle;
    int cast_shadows;
    int visible;
    int xr_avatar;
    int avatar_grasp[2];
    int layer;
    int trigger;
    int collision_disabled;
    int fall_from_descending_platform;
    int grounded;
    int colliding;
    char *text;
    char *asset_path;
    char *mesh_path;
    char **material_names;
    char **material_textures;
    size_t material_count;
    ZSharpGamePartPose *part_poses;
    size_t part_pose_count;
    ZSharpSpringConfig *spring_config;
    ZSharpGameSpringState *spring_state;
    int spring_bones_enabled;
    int is_ai;
    char **nav_aliases;
    char **nav_ids;
    size_t nav_count;
    char *nav_target;
    float nav_speed;
    int nav_reachable;
    int nav_moving;
    float *nav_path; /* X/Z coordinate pairs */
    size_t nav_path_count;
    size_t nav_path_step;
    char *audio_path;
    float audio_volume;
    float audio_pitch;
    float tone_frequency;
    float tone_duration;
    int audio_loop;
    int audio_autoplay;
    int audio_on_collision;
    void *audio_stream;
    void *audio_buffer;
    unsigned audio_length;
    int audio_started;
    int audio_playing;
    int was_colliding;
    int spawn_initialized;
    int is_audio_source;
    char **attribute_ids;
    int *attribute_active;
    size_t attribute_count;
} ZSharpGameObject;

static inline int zsharp_game_object_collision_enabled(const ZSharpGameObject *object) {
    return !object->collision_disabled && object->collider != ZGAME_COLLIDER_NONE;
}

typedef struct ZSharpGameInput {
    int keys[ZGAME_KEY_COUNT];
    int mouse_left;
    int mouse_right;
    float mouse_x;
    float mouse_y;
    float mouse_delta_x;
    float mouse_delta_y;
    int mouse_captured;
} ZSharpGameInput;

typedef struct ZSharpGameModel {
    size_t focused_button; /* Object index + 1, zero means no focus. */
    size_t xr_hovered_buttons[2]; /* Global object index + 1, independently per controller. */
    int xr_ui_active; /* XR pointers replace desktop screen-space hover while active. */
    uint64_t scene_generation; /* Invalidates rendered interaction snapshots on scene changes. */
    int is_3d;
    struct ZSharpMeshCollision *mesh_collisions;
    ZSharpGameScene *scenes;
    size_t scene_count;
    ZSharpGameObject *objects;
    size_t object_count;
    size_t object_capacity; /* Amortized scene construction, trimmed after load. */
    struct ZSharpGameInstanceIndex *instance_index;
    ZSharpGameSpringSystem *spring_system;
    int validation_mode; /* project checks may see aliases in inactive scenes */
    ZSharpGameObject *definitions;
    size_t definition_count;
    char *active_scene;
    char *project_root;
    ZSharpAnimationFile *animations;
    size_t animation_count;
    ZSharpGameInput input;
    double elapsed;
    double delta;
    double render_delta;
} ZSharpGameModel;

int zsharp_game_model_load(const char *project_root,
                           ZSharpGameModel *model, char *error,
                           size_t error_size);
int zsharp_game_model_validate(const char *project_root,
                               char *error, size_t error_size);
void zsharp_game_model_free(ZSharpGameModel *model);
void zsharp_game_model_update(ZSharpGameModel *model, double delta_seconds);
int zsharp_game_model_owns_object_property(const char *field, int writing);
int zsharp_game_model_get_object_property(const ZSharpGameModel *model,
    size_t index, const char *field, ZSharpWindowReadType *type, char **text,
    char *error, size_t error_size);
int zsharp_game_model_set_object_property(ZSharpGameModel *model,
    size_t index, const char *field, ZSharpWindowValueType value_type,
    const char *value, char *error, size_t error_size);
int zsharp_game_model_owns_property(const ZSharpGameModel *model,
                                    const char *path);
int zsharp_game_model_validate_instance_path(const ZSharpGameModel *model,
    const char *path, char *error, size_t error_size);
int zsharp_game_model_get_property(const ZSharpGameModel *model,
                                   const char *path,
                                   ZSharpWindowReadType *type, char **text,
                                   char *error, size_t error_size);
int zsharp_game_model_set_property(ZSharpGameModel *model, const char *path,
                                   ZSharpWindowValueType value_type,
                                   const char *value, char *error,
                                   size_t error_size);
void zsharp_game_model_frame(const ZSharpGameModel *model,
                             ZSharpGameRenderFrame *frame,
                             ZSharpGameRenderObject **objects);
const char *zsharp_game_model_scene_title(const ZSharpGameModel *model);
const char *zsharp_game_model_scene_icon(const ZSharpGameModel *model);
const ZSharpGameObject *zsharp_game_model_button_at(const ZSharpGameModel *model,
                                                   float mouse_x, float mouse_y);
void zsharp_game_model_focus_next(ZSharpGameModel *model, int backwards);
/* Opt-in executable regression; never runs during normal game loading. */
int zsharp_game_model_ui_regression(char *error, size_t error_size);

#endif
