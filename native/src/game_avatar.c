#include "game_avatar.h"
#include "game_vulkan.h"
#include "ufbx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AVATAR_PI 3.14159265358979323846
#define AVATAR_OVERRIDE_COUNT 42

typedef struct AvatarLimb {
    const ufbx_node *joint[3];
    ufbx_quat rotation[3];
    ufbx_quat parent_rotation;
    ufbx_vec3 origin, end;
    double length[2];
} AvatarLimb;

struct ZSharpGameAvatarRig {
    AvatarLimb arms[2], legs[2];
    const ufbx_node *fingers[2][5][3];
};

static ufbx_vec3 sum(ufbx_vec3 a, ufbx_vec3 b) {
    return (ufbx_vec3){a.x + b.x, a.y + b.y, a.z + b.z};
}

static ufbx_vec3 difference(ufbx_vec3 a, ufbx_vec3 b) {
    return (ufbx_vec3){a.x - b.x, a.y - b.y, a.z - b.z};
}

static ufbx_vec3 scale(ufbx_vec3 v, double s) {
    return (ufbx_vec3){v.x * s, v.y * s, v.z * s};
}

static double dot(ufbx_vec3 a, ufbx_vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static ufbx_vec3 cross(ufbx_vec3 a, ufbx_vec3 b) {
    return (ufbx_vec3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
                       a.x * b.y - a.y * b.x};
}

static ufbx_vec3 unit(ufbx_vec3 v, ufbx_vec3 fallback) {
    double squared = dot(v, v);
    return squared > 1e-12 ? scale(v, 1.0 / sqrt(squared)) : fallback;
}

static double clamp(double value, double lo, double hi) {
    return fmin(hi, fmax(lo, value));
}

static ufbx_quat inverse(ufbx_quat q) {
    return (ufbx_quat){-q.x, -q.y, -q.z, q.w};
}

static ufbx_quat yaw(double angle) {
    double half = angle * AVATAR_PI / 360.0;
    return (ufbx_quat){0, sin(half), 0, cos(half)};
}

static ufbx_quat euler(float pitch, float heading, float roll) {
    return ufbx_euler_to_quat((ufbx_vec3){pitch, heading, roll}, UFBX_ROTATION_ORDER_XYZ);
}

static ufbx_quat from_to(ufbx_vec3 from, ufbx_vec3 to) {
    double agreement = dot(from, to);
    ufbx_vec3 axis = cross(from, to);
    if (agreement < -0.999999) {
        axis = unit(cross(from, (ufbx_vec3){1, 0, 0}), (ufbx_vec3){0, 0, 1});
        return (ufbx_quat){axis.x, axis.y, axis.z, 0};
    }
    return ufbx_quat_normalize((ufbx_quat){axis.x, axis.y, axis.z, 1 + agreement});
}

void zsharp_game_avatar_frame(ZSharpGameAvatarFrame *frame,
    ZSharpGameAvatarMotion *motion, const ZSharpXRState *input, double delta) {
    memset(frame, 0, sizeof(*frame));
    frame->input = input;
    if (!input->active || !input->head.tracked) {
        motion->initialized = 0;
        motion->speed = 0.0f;
        return;
    }
    ufbx_quat rig_yaw = yaw(input->rig_rotation[1]);
    ufbx_quat head_rotation = euler(input->head.rotation[0],
        input->head.rotation[1], input->head.rotation[2]);
    ufbx_vec3 forward = ufbx_quat_rotate_vec3(
        ufbx_quat_mul(rig_yaw, head_rotation), (ufbx_vec3){0, 0, -1});
    ufbx_vec3 origin = ufbx_quat_rotate_vec3(rig_yaw, (ufbx_vec3){
        input->head.position[0], 0, input->head.position[2]});
    double horizontal = hypot(forward.x, forward.z);
    if (horizontal < 0.1)
        forward = ufbx_quat_rotate_vec3(rig_yaw, (ufbx_vec3){0, 0, -1});
    else forward = (ufbx_vec3){forward.x / horizontal, 0, forward.z / horizontal};

    if (motion->standing_height == 0.0f && input->focused)
        motion->standing_height = (float)clamp(input->head.position[1], 1.30, 2.08);
    frame->scale = motion->standing_height > 0.0f
        ? motion->standing_height / 1.686f : 1.0f;
    frame->x = input->rig_position[0] + (float)origin.x - (float)forward.x * 0.07f;
    frame->y = input->rig_position[1];
    frame->z = input->rig_position[2] + (float)origin.z - (float)forward.z * 0.07f;
    frame->yaw = (float)(atan2(forward.x, forward.z) * 180.0 / AVATAR_PI);
    frame->tracked = 1;

    double speed = 0.0;
    if (motion->initialized && delta > 0.0 && input->focused &&
        input->hands[0].pose.tracked && input->hands[1].pose.tracked &&
        hypot(input->hands[0].stick[0], input->hands[0].stick[1]) >= 0.15) {
        double dx = input->rig_position[0] - motion->previous_x;
        double dz = input->rig_position[2] - motion->previous_z;
        double distance = hypot(dx, dz);
        if (distance < 0.25) speed = fmin(distance / delta, 2.5);
    }
    motion->previous_x = input->rig_position[0];
    motion->previous_z = input->rig_position[2];
    motion->initialized = 1;
    motion->speed += (float)((speed - motion->speed) * clamp(delta * 13.0, 0.0, 1.0));
    frame->stride = (float)clamp((motion->speed - 0.08) / 1.2, 0.0, 1.0);
    if (frame->stride > 0)
        motion->phase = fmod(motion->phase + fmin(delta, 0.05) *
                            (0.78 + frame->stride * 0.44), 1.0);
    frame->phase = motion->phase;
}

void zsharp_game_avatar_place(ZSharpGameRenderObject *object,
    const ZSharpGameAvatarFrame *frame) {
    object->visible = object->visible && frame && frame->tracked;
    if (!object->visible) return;
    object->x = frame->x;
    object->y = frame->y;
    object->z = frame->z;
    object->rotation = object->rotation_x = object->rotation_z = 0;
    object->rotation_y = frame->yaw;
    object->scale_x *= frame->scale;
    object->scale_y *= frame->scale;
    object->scale_z *= frame->scale;
}

static int resolve_limb(AvatarLimb *limb, const ufbx_scene *scene, char side,
                        const char *const names[3]) {
    for (size_t index = 0; index < 3; index++) {
        char name[64];
        snprintf(name, sizeof(name), "Bip01 %c %s", side, names[index]);
        const ufbx_node *node = ufbx_find_node(scene, name);
        if (node == NULL || node->bone == NULL || node->parent == NULL ||
            (index > 0 && node->parent != limb->joint[index - 1])) return 0;
        limb->joint[index] = node;
        limb->rotation[index] = ufbx_matrix_to_transform(&node->node_to_world).rotation;
    }
    limb->parent_rotation = ufbx_matrix_to_transform(&limb->joint[0]->parent->node_to_world).rotation;
    limb->origin = limb->joint[0]->node_to_world.cols[3];
    limb->end = limb->joint[2]->node_to_world.cols[3];
    for (size_t index = 0; index < 2; index++) {
        ufbx_vec3 offset = limb->joint[index + 1]->local_transform.translation;
        if (!(offset.x > 0.0) || fabs(offset.y) > 0.01 || fabs(offset.z) > 0.01)
            return 0;
        limb->length[index] = offset.x;
    }
    return 1;
}

ZSharpGameAvatarRig *zsharp_game_avatar_rig(const ufbx_scene *scene) {
    static const char *const arm[3] = {"UpperArm", "Forearm", "Hand"};
    static const char *const leg[3] = {"Thigh", "Calf", "Foot"};
    ZSharpGameAvatarRig *rig = calloc(1, sizeof(*rig));
    if (rig == NULL) return NULL;
    for (size_t hand = 0; hand < 2; hand++) {
        char side = hand ? 'R' : 'L';
        if (!resolve_limb(&rig->arms[hand], scene, side, arm) ||
            !resolve_limb(&rig->legs[hand], scene, side, leg)) goto invalid_rig;
        for (size_t digit = 0; digit < 5; digit++) {
            for (size_t part = 0; part < 3; part++) {
                char name[64];
                if (part == 0)
                    snprintf(name, sizeof(name), "Bip01 %c Finger%zu", side, digit);
                else
                    snprintf(name, sizeof(name), "Bip01 %c Finger%zu%zu", side, digit, part);
                rig->fingers[hand][digit][part] = ufbx_find_node(scene, name);
                if (rig->fingers[hand][digit][part] == NULL) goto invalid_rig;
            }
        }
    }
    return rig;
invalid_rig:
    free(rig);
    return NULL;
}

static void override_joint(ufbx_transform_override *out, const ufbx_node *node,
                           ufbx_quat rotation, double stretch) {
    out->node_id = node->typed_id;
    out->transform = node->local_transform;
    out->transform.rotation = rotation;
    out->transform.translation.x *= stretch;
}

static ufbx_quat orient_bone(ufbx_quat rest, ufbx_vec3 target) {
    ufbx_vec3 axis = {1, 0, 0};
    ufbx_vec3 original = unit(ufbx_quat_rotate_vec3(rest, axis), axis);
    return ufbx_quat_mul(from_to(original, target), rest);
}

static void solve_limb(ufbx_transform_override out[3], const AvatarLimb *limb,
                       ufbx_vec3 target, ufbx_vec3 pole, ufbx_quat end_rotation,
                       double max_stretch) {
    ufbx_vec3 offset = difference(target, limb->origin);
    ufbx_vec3 forward = unit(offset, (ufbx_vec3){0, -1, 0});
    double reach = sqrt(dot(offset, offset));
    double total = limb->length[0] + limb->length[1];
    double stretch = clamp(reach / (total * 0.997), 1.0, max_stretch);
    double first = limb->length[0] * stretch;
    double second = limb->length[1] * stretch;
    double distance = clamp(reach, fabs(first - second) + 0.01, total * stretch * 0.997);
    double along = (first * first - second * second + distance * distance) / (2 * distance);
    double bend = sqrt(fmax(0.0, first * first - along * along));
    ufbx_vec3 across = difference(pole, scale(forward, dot(pole, forward)));
    if (dot(across, across) < 1e-8) {
        ufbx_vec3 alternate = {0, 0, -1};
        across = difference(alternate, scale(forward, dot(alternate, forward)));
    }
    across = unit(across, (ufbx_vec3){1, 0, 0});
    ufbx_vec3 elbow = sum(scale(forward, along), scale(across, bend));
    ufbx_vec3 wrist = scale(forward, distance);
    ufbx_quat first_rotation = orient_bone(limb->rotation[0], unit(elbow, forward));
    ufbx_quat second_rotation = orient_bone(limb->rotation[1],
                                            unit(difference(wrist, elbow), forward));
    override_joint(&out[0], limb->joint[0],
        ufbx_quat_mul(inverse(limb->parent_rotation), first_rotation), 1.0);
    override_joint(&out[1], limb->joint[1],
        ufbx_quat_mul(inverse(first_rotation), second_rotation), stretch);
    override_joint(&out[2], limb->joint[2],
        ufbx_quat_mul(inverse(second_rotation), end_rotation), stretch);
}

static size_t apply_legs(ufbx_transform_override *out, const ZSharpGameAvatarRig *rig,
                         const ZSharpGameAvatarFrame *frame) {
    if (frame->stride <= 0.0f) return 0;
    for (size_t index = 0; index < 2; index++) {
        const AvatarLimb *leg = &rig->legs[index];
        double phase = fmod(frame->phase + index * 0.5, 1.0);
        double swing = phase >= 0.6 ? (phase - 0.6) / 0.4 : 0.0;
        double fore = phase < 0.6
            ? 1.0 - 2.0 * phase / 0.6 : -cos(swing * AVATAR_PI);
        double lift = sin(swing * AVATAR_PI);
        ufbx_vec3 foot = leg->end;
        foot.z += fore * 17.0 * frame->stride;
        foot.y += lift * 8.0 * frame->stride;
        ufbx_quat foot_rotation = ufbx_quat_mul(
            euler((float)(-lift * 14.0 * frame->stride), 0, 0), leg->rotation[2]);
        solve_limb(out + index * 3, leg, foot, (ufbx_vec3){0, 0, 1},
                   foot_rotation, 1.0);
    }
    return 6;
}

static size_t apply_arm(ufbx_transform_override *out, const ZSharpGameAvatarRig *rig,
    size_t hand, const ZSharpGameAvatarFrame *frame, const ZSharpGameRenderObject *object,
    const float extent[3]) {
    const ZSharpXRHand *controller = &frame->input->hands[hand];
    if (!controller->pose.tracked) return 0;
    const float *position = controller->pose.position;
    const float *rotation = controller->pose.rotation;
    ufbx_quat rig_yaw = yaw(frame->input->rig_rotation[1]);
    ufbx_quat body_inverse = inverse(yaw(frame->yaw));
    ufbx_quat grip = euler(rotation[0], rotation[1], rotation[2]);
    ufbx_vec3 wrist = sum((ufbx_vec3){position[0], position[1], position[2]},
                          ufbx_quat_rotate_vec3(grip, (ufbx_vec3){0, 0, 0.055}));
    wrist = ufbx_quat_rotate_vec3(rig_yaw, wrist);
    wrist = sum(wrist, (ufbx_vec3){frame->input->rig_position[0] - object->x,
        frame->input->rig_position[1] - object->y, frame->input->rig_position[2] - object->z});
    wrist = ufbx_quat_rotate_vec3(body_inverse, wrist);
    wrist.x *= extent[0] / (object->width * object->scale_x);
    wrist.y *= extent[1] / (object->height * object->scale_y);
    wrist.z *= extent[2] / (object->depth * object->scale_z);
    /* Rocketbox's local +X points through the fingertips. The mirrored roll
       puts each thumb on the controller's inner edge. */
    ufbx_quat grip_to_hand = ufbx_quat_mul(yaw(90), euler(hand ? -90 : 90, 0, 0));
    ufbx_quat wrist_rotation = ufbx_quat_mul(body_inverse,
        ufbx_quat_mul(rig_yaw, ufbx_quat_mul(grip, grip_to_hand)));
    solve_limb(out, &rig->arms[hand], wrist, (ufbx_vec3){hand ? -0.42 : 0.42, -1, -0.34},
               wrist_rotation, 1.17);

    double curls[5];
    curls[0] = controller->held[hand ? ZXR_B : ZXR_Y] ? 1.0 : 0.0;
    curls[1] = clamp(controller->trigger, 0.0, 1.0);
    curls[2] = curls[3] = curls[4] = clamp(controller->grip, 0.0, 1.0);
    if (object->avatar_grasp[hand]) {
        curls[0] = 0.7; curls[1] = 0.62; curls[2] = curls[3] = curls[4] = 0.85;
    }
    size_t count = 3;
    for (size_t digit = 0; digit < 5; digit++) {
        static const double bend[3] = {45.0, 41.0, 26.0};
        if (curls[digit] <= 0.0) continue;
        for (size_t part = 0; part < 3; part++) {
            const ufbx_node *bone = rig->fingers[hand][digit][part];
            float degrees = (float)(curls[digit] * bend[part] * (digit == 0 ? 0.60 : 1.0));
            ufbx_quat flex = digit == 0
                ? euler(0, hand ? degrees : -degrees, -degrees * 0.35f)
                : euler(0, 0, -degrees);
            override_joint(&out[count++], bone,
                ufbx_quat_mul(bone->local_transform.rotation, flex), 1.0);
        }
    }
    return count;
}

static int by_node_id(const void *a, const void *b) {
    const ufbx_transform_override *left = a, *right = b;
    return (left->node_id > right->node_id) - (left->node_id < right->node_id);
}

ufbx_scene *zsharp_game_avatar_skin(const ufbx_scene *scene,
    const ZSharpGameAvatarRig *rig, const ZSharpGameAvatarFrame *frame,
    const ZSharpGameRenderObject *object, const float source_extent[3],
    char *error, size_t error_size) {
    ufbx_transform_override overrides[AVATAR_OVERRIDE_COUNT];
    ufbx_anim_opts options = {0};
    ufbx_evaluate_opts skin = {0};
    ufbx_error detail;
    if (frame == NULL || !frame->tracked) return NULL;
    if (rig == NULL) {
        if (error && error_size)
            snprintf(error, error_size, "xrAvatar needs a full Rocketbox Bip01 rig");
        return NULL;
    }
    size_t count = apply_legs(overrides, rig, frame);
    for (size_t hand = 0; hand < 2; hand++)
        count += apply_arm(overrides + count, rig, hand, frame, object, source_extent);
    if (count == 0) return NULL;
    qsort(overrides, count, sizeof(overrides[0]), by_node_id);
    options.transform_overrides.data = overrides;
    options.transform_overrides.count = count;
    ufbx_anim *animation = ufbx_create_anim(scene, &options, &detail);
    ufbx_scene *posed = NULL;
    if (animation != NULL) {
        skin.evaluate_skinning = true;
        posed = ufbx_evaluate_scene(scene, animation, 0, &skin, &detail);
        ufbx_free_anim(animation);
    }
    if (posed == NULL && error && error_size)
        snprintf(error, error_size, "could not skin XR avatar: %.180s", detail.description.data);
    return posed;
}

int zsharp_game_avatar_hides_material(const ufbx_material *material) {
    static const char *const suffixes[] = {"_head", "_opacity"};
    if (material == NULL) return 0;
    for (size_t index = 0; index < sizeof(suffixes) / sizeof(suffixes[0]); index++) {
        size_t length = strlen(suffixes[index]);
        if (material->name.length >= length &&
            !memcmp(material->name.data + material->name.length - length, suffixes[index], length))
            return 1;
    }
    return 0;
}
