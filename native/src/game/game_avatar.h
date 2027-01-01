#ifndef ZSHARP_GAME_AVATAR_H
#define ZSHARP_GAME_AVATAR_H

#include "xr/xr_input.h"

typedef struct ZSharpGameRenderObject ZSharpGameRenderObject;
typedef struct ZSharpGameAvatarRig ZSharpGameAvatarRig;
typedef struct ufbx_scene ufbx_scene;
typedef struct ufbx_material ufbx_material;

typedef struct ZSharpGameAvatarMotion {
    double phase;
    float speed;
    float previous_x, previous_z;
    float standing_height;
    int initialized;
} ZSharpGameAvatarMotion;

typedef struct ZSharpGameAvatarFrame {
    const ZSharpXRState *input;
    float x, y, z, yaw, scale;
    double phase;
    float stride;
    int tracked;
} ZSharpGameAvatarFrame;

void zsharp_game_avatar_frame(ZSharpGameAvatarFrame *frame,
    ZSharpGameAvatarMotion *motion, const ZSharpXRState *input, double delta);
void zsharp_game_avatar_place(ZSharpGameRenderObject *object,
    const ZSharpGameAvatarFrame *frame);
ZSharpGameAvatarRig *zsharp_game_avatar_rig(const ufbx_scene *scene);
ufbx_scene *zsharp_game_avatar_skin(const ufbx_scene *scene,
    const ZSharpGameAvatarRig *rig, const ZSharpGameAvatarFrame *frame,
    const ZSharpGameRenderObject *object, const float source_extent[3],
    char *error, size_t error_size);
int zsharp_game_avatar_hides_material(const ufbx_material *material);

#endif
