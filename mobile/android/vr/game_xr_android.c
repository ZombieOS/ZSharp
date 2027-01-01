#include "xr_gles.h"
#include "android/window_android.h"
#include "android/player_runtime.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct XREye {
    XrSwapchain swapchain;
    XrSwapchainImageOpenGLESKHR *images;
    uint32_t width, height, image_count;
    GLenum format;
} XREye;

struct ZSharpGameXR {
    jobject activity;
    XrInstance instance;
    XrSystemId system;
    XrSession session;
    XrSpace space, head, grip_space[2], aim_space[2];
    XrActionSet actions;
    XrAction grip_pose, aim_pose, trigger, squeeze, select, stick, stick_click, buttons[4], haptic;
    XrPath hands[2];
    XREye eyes[2];
    XREye panel;
    XrView views[2];
    XrFrameState frame;
    ZSharpXRGles *graphics;
    XrEnvironmentBlendMode blend;
    int running, focused, begun, views_valid;
    unsigned vibration_seen[2];
    size_t hover[2];
};

static int check(XrResult result, const char *operation, char *error, size_t cap) {
    if (XR_SUCCEEDED(result)) return 1;
    snprintf(error, cap, "%s failed (OpenXR %d)", operation, (int)result);
    return 0;
}

#define XR_TRY(call) do { if (!check((call), #call, error, cap)) return 0; } while (0)

static XrPosef identity(void) {
    return (XrPosef){.orientation.w = 1.f};
}

static int setup_session(ZSharpGameXR *xr, char *error, size_t cap) {
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    jobject activity = SDL_GetAndroidActivity();
    JavaVM *vm = NULL;
    if (!env || !activity || (*env)->GetJavaVM(env, &vm) != JNI_OK) {
        if (env && activity) (*env)->DeleteLocalRef(env, activity);
        snprintf(error, cap, "Android did not provide an Activity for OpenXR");
        return 0;
    }
    xr->activity = (*env)->NewGlobalRef(env, activity);
    (*env)->DeleteLocalRef(env, activity);
    if (!xr->activity) {
        snprintf(error, cap, "Could not retain the Android Activity for OpenXR");
        return 0;
    }

    PFN_xrVoidFunction function = NULL;
    XrResult result = xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &function);
    if (XR_FAILED(result) || !function) {
        snprintf(error, cap, "The Android OpenXR loader cannot initialize");
        return 0;
    }
    XrLoaderInitInfoAndroidKHR loader = {
        .type = XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR,
        .applicationVM = vm, .applicationContext = xr->activity
    };
    result = ((PFN_xrInitializeLoaderKHR)function)((const XrLoaderInitInfoBaseHeaderKHR *)&loader);
    if (!check(result, "Initialize Android OpenXR loader", error, cap)) return 0;

    const char *extensions[] = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME
    };
    XrInstanceCreateInfoAndroidKHR android = {
        .type = XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR,
        .applicationVM = vm, .applicationActivity = xr->activity
    };
    XrInstanceCreateInfo create = {
        .type = XR_TYPE_INSTANCE_CREATE_INFO, .next = &android,
        .applicationInfo = {.applicationName = "Z# Standalone VR Player", .engineName = "ZVM",
                            .apiVersion = XR_MAKE_VERSION(1, 0, 0)},
        .enabledExtensionCount = 2, .enabledExtensionNames = extensions
    };
    result = xrCreateInstance(&create, &xr->instance);
    if (!check(result, "Create OpenXR instance. Check that the headset has an OpenXR runtime",
               error, cap)) return 0;

    XrSystemGetInfo system = {.type = XR_TYPE_SYSTEM_GET_INFO,
                             .formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XR_TRY(xrGetSystem(xr->instance, &system, &xr->system));
    XR_TRY(xrGetInstanceProcAddr(xr->instance, "xrGetOpenGLESGraphicsRequirementsKHR", &function));
    XrGraphicsRequirementsOpenGLESKHR requirements = {.type = XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    XR_TRY(((PFN_xrGetOpenGLESGraphicsRequirementsKHR)function)(xr->instance, xr->system, &requirements));
    xr->graphics = zsharp_xr_gles_create(requirements.minApiVersionSupported, error, cap);
    if (!xr->graphics) return 0;
    XrGraphicsBindingOpenGLESAndroidKHR binding = zsharp_xr_gles_binding(xr->graphics);
    XrSessionCreateInfo session = {.type = XR_TYPE_SESSION_CREATE_INFO, .next = &binding,
                                   .systemId = xr->system};
    XR_TRY(xrCreateSession(xr->instance, &session, &xr->session));

    XrReferenceSpaceCreateInfo space = {.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO,
        .referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE, .poseInReferenceSpace = identity()};
    if (XR_FAILED(xrCreateReferenceSpace(xr->session, &space, &xr->space))) {
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        space.poseInReferenceSpace.position.y = -1.6f;
        XR_TRY(xrCreateReferenceSpace(xr->session, &space, &xr->space));
    }
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    space.poseInReferenceSpace = identity();
    XR_TRY(xrCreateReferenceSpace(xr->session, &space, &xr->head));
    return 1;
}

static int create_swapchain(ZSharpGameXR *xr, XREye *eye, uint32_t width,
                            uint32_t height, int64_t format, char *error, size_t cap) {
    eye->width = width;
    eye->height = height;
    eye->format = (GLenum)format;
    XrSwapchainCreateInfo swapchain = {
        .type = XR_TYPE_SWAPCHAIN_CREATE_INFO,
        .usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT,
        .format = format, .width = width, .height = height,
        .sampleCount = 1, .faceCount = 1, .arraySize = 1, .mipCount = 1};
    XR_TRY(xrCreateSwapchain(xr->session, &swapchain, &eye->swapchain));
    XR_TRY(xrEnumerateSwapchainImages(eye->swapchain, 0, &eye->image_count, NULL));
    eye->images = calloc(eye->image_count, sizeof(*eye->images));
    if (eye->images == NULL) {
        snprintf(error, cap, "Out of memory allocating OpenXR swapchain images");
        return 0;
    }
    for (uint32_t image = 0; image < eye->image_count; image++)
        eye->images[image].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
    XR_TRY(xrEnumerateSwapchainImages(eye->swapchain, eye->image_count, &eye->image_count,
            (XrSwapchainImageBaseHeader *)eye->images));
    return 1;
}

static int setup_swapchains(ZSharpGameXR *xr, uint32_t panel_width,
                           uint32_t panel_height, char *error, size_t cap) {
    uint32_t count = 0;
    XrViewConfigurationView views[2] = {
        {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}, {.type = XR_TYPE_VIEW_CONFIGURATION_VIEW}
    };
    XR_TRY(xrEnumerateViewConfigurationViews(xr->instance, xr->system,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &count, views));
    if (count != 2) {
        snprintf(error, cap, "Standalone VR requires two OpenXR eye views");
        return 0;
    }

    XR_TRY(xrEnumerateEnvironmentBlendModes(xr->instance, xr->system,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count, NULL));
    XrEnvironmentBlendMode *modes = calloc(count, sizeof(*modes));
    if (!modes) goto memory_error;
    XrResult result = xrEnumerateEnvironmentBlendModes(xr->instance, xr->system,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, count, &count, modes);
    if (XR_SUCCEEDED(result) && count) {
        xr->blend = modes[0];
        for (uint32_t i = 0; i < count; i++)
            if (modes[i] == XR_ENVIRONMENT_BLEND_MODE_OPAQUE) xr->blend = modes[i];
    }
    free(modes);
    if (!check(result, "Enumerate OpenXR blend modes", error, cap)) return 0;
    if (!xr->blend) {
        snprintf(error, cap, "The headset reported no compatible OpenXR blend mode");
        return 0;
    }

    XR_TRY(xrEnumerateSwapchainFormats(xr->session, 0, &count, NULL));
    int64_t *formats = calloc(count, sizeof(*formats));
    if (!formats) goto memory_error;
    result = xrEnumerateSwapchainFormats(xr->session, count, &count, formats);
    int64_t format = 0;
    const int64_t preferred = panel_width != 0 ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    const int64_t fallback = panel_width != 0 ? GL_RGBA8 : GL_SRGB8_ALPHA8;
    if (XR_SUCCEEDED(result)) {
        for (uint32_t i = 0; i < count; i++) {
            if (formats[i] == preferred) {format = preferred; break;}
            if (formats[i] == fallback) format = fallback;
        }
    }
    free(formats);
    if (!check(result, "Enumerate OpenXR swapchain formats", error, cap)) return 0;
    if (!format) {
        snprintf(error, cap, "The headset does not support an RGBA8 OpenGL ES swapchain");
        return 0;
    }

    if (panel_width != 0)
        return create_swapchain(xr, &xr->panel, panel_width, panel_height, format, error, cap);
    return create_swapchain(xr, &xr->eyes[0], views[0].recommendedImageRectWidth,
                            views[0].recommendedImageRectHeight, format, error, cap) &&
           create_swapchain(xr, &xr->eyes[1], views[1].recommendedImageRectWidth,
                            views[1].recommendedImageRectHeight, format, error, cap);

memory_error:
    snprintf(error, cap, "Out of memory allocating OpenXR swapchains");
    return 0;
}

static int create_action(ZSharpGameXR *xr, XrAction *action, const char *name,
                         XrActionType type, char *error, size_t cap) {
    XrActionCreateInfo info = {
        .type = XR_TYPE_ACTION_CREATE_INFO, .actionType = type,
        .countSubactionPaths = 2, .subactionPaths = xr->hands
    };
    snprintf(info.actionName, sizeof(info.actionName), "%s", name);
    snprintf(info.localizedActionName, sizeof(info.localizedActionName), "%s", name);
    return check(xrCreateAction(xr->actions, &info, action), "Create controller action", error, cap);
}

static int suggest_bindings(ZSharpGameXR *xr, int touch, char *error, size_t cap) {
    XrActionSuggestedBinding bindings[18];
    uint32_t count = 0;
    for (int hand = 0; hand < 2; hand++) {
        const char *root = hand ? "/user/hand/right" : "/user/hand/left";
        const struct { XrAction action; const char *path; } inputs[] = {
            {xr->grip_pose, "/input/grip/pose"}, {xr->aim_pose, "/input/aim/pose"},
            {xr->haptic, "/output/haptic"},
            {touch ? xr->trigger : xr->select, touch ? "/input/trigger/value" : "/input/select/click"},
            {xr->squeeze, "/input/squeeze/value"}, {xr->stick, "/input/thumbstick"},
            {xr->stick_click, "/input/thumbstick/click"},
            {xr->buttons[hand ? 0 : 2], hand ? "/input/a/click" : "/input/x/click"},
            {xr->buttons[hand ? 1 : 3], hand ? "/input/b/click" : "/input/y/click"}
        };
        for (int input = 0; input < (touch ? 9 : 4); input++) {
            char path[128];
            snprintf(path, sizeof(path), "%s%s", root, inputs[input].path);
            bindings[count].action = inputs[input].action;
            XR_TRY(xrStringToPath(xr->instance, path, &bindings[count].binding));
            count++;
        }
    }
    XrInteractionProfileSuggestedBinding profile = {.type = XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING,
        .countSuggestedBindings = count, .suggestedBindings = bindings};
    const char *path = touch ? "/interaction_profiles/oculus/touch_controller" :
                               "/interaction_profiles/khr/simple_controller";
    XR_TRY(xrStringToPath(xr->instance, path, &profile.interactionProfile));
    XrResult result = xrSuggestInteractionProfileBindings(xr->instance, &profile);
    if (touch && result == XR_ERROR_PATH_UNSUPPORTED) return 1;
    return check(result, "Suggest OpenXR controller bindings", error, cap);
}

static int setup_actions(ZSharpGameXR *xr, char *error, size_t cap) {
    XrActionSetCreateInfo set = {.type = XR_TYPE_ACTION_SET_CREATE_INFO,
                                .actionSetName = "gameplay", .localizedActionSetName = "Gameplay"};
    XR_TRY(xrStringToPath(xr->instance, "/user/hand/left", &xr->hands[0]));
    XR_TRY(xrStringToPath(xr->instance, "/user/hand/right", &xr->hands[1]));
    XR_TRY(xrCreateActionSet(xr->instance, &set, &xr->actions));
    const struct { XrAction *action; const char *name; XrActionType type; } definitions[] = {
        {&xr->grip_pose, "grip_pose", XR_ACTION_TYPE_POSE_INPUT},
        {&xr->aim_pose, "aim_pose", XR_ACTION_TYPE_POSE_INPUT},
        {&xr->trigger, "trigger", XR_ACTION_TYPE_FLOAT_INPUT},
        {&xr->squeeze, "grip", XR_ACTION_TYPE_FLOAT_INPUT},
        {&xr->select, "select", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->stick, "stick", XR_ACTION_TYPE_VECTOR2F_INPUT},
        {&xr->stick_click, "stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->buttons[0], "a", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->buttons[1], "b", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->buttons[2], "x", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->buttons[3], "y", XR_ACTION_TYPE_BOOLEAN_INPUT},
        {&xr->haptic, "vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT}
    };
    for (size_t i = 0; i < sizeof(definitions) / sizeof(definitions[0]); i++)
        if (!create_action(xr, definitions[i].action, definitions[i].name, definitions[i].type,
                           error, cap)) return 0;
    if (!suggest_bindings(xr, 0, error, cap) || !suggest_bindings(xr, 1, error, cap)) return 0;
    XrSessionActionSetsAttachInfo attach = {.type = XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO,
                                          .countActionSets = 1, .actionSets = &xr->actions};
    XR_TRY(xrAttachSessionActionSets(xr->session, &attach));
    for (int hand = 0; hand < 2; hand++) {
        XrActionSpaceCreateInfo space = {.type = XR_TYPE_ACTION_SPACE_CREATE_INFO,
            .action = xr->grip_pose, .subactionPath = xr->hands[hand], .poseInActionSpace = identity()};
        XR_TRY(xrCreateActionSpace(xr->session, &space, &xr->grip_space[hand]));
        space.action = xr->aim_pose;
        XR_TRY(xrCreateActionSpace(xr->session, &space, &xr->aim_space[hand]));
    }
    return 1;
}

static ZSharpGameXR *create_session(uint32_t panel_width, uint32_t panel_height,
                                    char *error, size_t cap) {
    ZSharpGameXR *xr = calloc(1, sizeof(*xr));
    if (!xr) {
        snprintf(error, cap, "Out of memory creating the standalone VR player");
        return NULL;
    }
    if (setup_session(xr, error, cap) &&
        setup_swapchains(xr, panel_width, panel_height, error, cap) &&
        setup_actions(xr, error, cap)) return xr;
    zsharp_game_xr_destroy(xr);
    return NULL;
}

ZSharpGameXR *zsharp_game_xr_create(char *error, size_t cap) {
    return create_session(0, 0, error, cap);
}

static int poll_events(ZSharpGameXR *xr, char *error, size_t cap) {
    while (1) {
        XrEventDataBuffer event = {.type = XR_TYPE_EVENT_DATA_BUFFER};
        XrResult result = xrPollEvent(xr->instance, &event);
        if (result == XR_EVENT_UNAVAILABLE) return 1;
        if (!check(result, "Read OpenXR session state", error, cap)) return 0;
        if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) return 2;
        if (event.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        const XrEventDataSessionStateChanged *changed = (const XrEventDataSessionStateChanged *)&event;
        if (changed->session != xr->session) continue;
        xr->focused = changed->state == XR_SESSION_STATE_FOCUSED;
        switch (changed->state) {
            case XR_SESSION_STATE_READY: {
                XrSessionBeginInfo begin = {.type = XR_TYPE_SESSION_BEGIN_INFO,
                    .primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
                XR_TRY(xrBeginSession(xr->session, &begin));
                xr->running = 1;
                break;
            }
            case XR_SESSION_STATE_STOPPING:
                XR_TRY(xrEndSession(xr->session));
                xr->running = 0;
                break;
            case XR_SESSION_STATE_LOSS_PENDING:
            case XR_SESSION_STATE_EXITING: return 2;
            default: break;
        }
    }
}

static void output_pose(const XrSpaceLocation *location, ZSharpXRPose *pose) {
    const XrSpaceLocationFlags valid = XR_SPACE_LOCATION_POSITION_VALID_BIT |
                                       XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    const XrSpaceLocationFlags tracked = XR_SPACE_LOCATION_POSITION_TRACKED_BIT |
                                         XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
    *pose = (ZSharpXRPose){0};
    if ((location->locationFlags & valid) != valid) return;
    pose->tracked = (location->locationFlags & tracked) == tracked;
    pose->position[0] = location->pose.position.x;
    pose->position[1] = location->pose.position.y;
    pose->position[2] = location->pose.position.z;
    const XrQuaternionf quaternion = location->pose.orientation;
    const float rotation[] = {quaternion.x, quaternion.y, quaternion.z, quaternion.w};
    zsharp_xr_orientation(rotation, pose->rotation);
}

static void clear_controller(ZSharpXRHand *hand) {
    hand->pose.tracked = hand->aim_tracked = 0;
    hand->trigger = hand->grip = hand->stick[0] = hand->stick[1] = 0;
    for (int button = 0; button < ZXR_BUTTONS; button++)
        zsharp_xr_button(hand, button, 0);
}

static float float_action(const ZSharpGameXR *xr, XrActionStateGetInfo info, XrAction action) {
    XrActionStateFloat state = {.type = XR_TYPE_ACTION_STATE_FLOAT};
    info.action = action;
    return XR_SUCCEEDED(xrGetActionStateFloat(xr->session, &info, &state)) && state.isActive
        ? state.currentState : 0.f;
}

static int bool_action(const ZSharpGameXR *xr, XrActionStateGetInfo info, XrAction action) {
    XrActionStateBoolean state = {.type = XR_TYPE_ACTION_STATE_BOOLEAN};
    info.action = action;
    return XR_SUCCEEDED(xrGetActionStateBoolean(xr->session, &info, &state)) &&
        state.isActive && state.currentState;
}

static int update_controller(ZSharpGameXR *xr, ZSharpXRState *state, int hand,
                             char *error, size_t cap) {
    ZSharpXRHand *out = &state->hands[hand];
    const XrTime time = xr->frame.predictedDisplayTime;
    XrSpaceLocation location = {.type = XR_TYPE_SPACE_LOCATION};
    XR_TRY(xrLocateSpace(xr->grip_space[hand], xr->space, time, &location));
    output_pose(&location, &out->pose);
    XrActionStateGetInfo get = {.type = XR_TYPE_ACTION_STATE_GET_INFO,
                               .action = xr->grip_pose, .subactionPath = xr->hands[hand]};
    XrActionStatePose grip = {.type = XR_TYPE_ACTION_STATE_POSE};
    XR_TRY(xrGetActionStatePose(xr->session, &get, &grip));
    out->pose.tracked = out->pose.tracked && grip.isActive;
    location = (XrSpaceLocation){.type = XR_TYPE_SPACE_LOCATION};
    XR_TRY(xrLocateSpace(xr->aim_space[hand], xr->space, time, &location));
    ZSharpXRPose aim;
    output_pose(&location, &aim);
    XrQuaternionf rotation = location.pose.orientation;
    memcpy(out->aim_position, aim.position, sizeof(aim.position));
    out->aim_orientation[0] = rotation.x;
    out->aim_orientation[1] = rotation.y;
    out->aim_orientation[2] = rotation.z;
    out->aim_orientation[3] = rotation.w;

    get.action = xr->aim_pose;
    XrActionStatePose pose = {.type = XR_TYPE_ACTION_STATE_POSE};
    XR_TRY(xrGetActionStatePose(xr->session, &get, &pose));
    out->aim_tracked = aim.tracked && pose.isActive;
    out->trigger = bool_action(xr, get, xr->select) ? 1.f : float_action(xr, get, xr->trigger);
    out->grip = float_action(xr, get, xr->squeeze);
    get.action = xr->stick;
    XrActionStateVector2f stick = {.type = XR_TYPE_ACTION_STATE_VECTOR2F};
    XR_TRY(xrGetActionStateVector2f(xr->session, &get, &stick));
    out->stick[0] = stick.isActive ? stick.currentState.x : 0;
    out->stick[1] = stick.isActive ? stick.currentState.y : 0;
    if (hypotf(out->stick[0], out->stick[1]) < .15f) out->stick[0] = out->stick[1] = 0;
    zsharp_xr_button(out, ZXR_TRIGGER, out->trigger >= .5f);
    zsharp_xr_button(out, ZXR_GRIP, out->grip >= .5f);
    zsharp_xr_button(out, ZXR_STICK, bool_action(xr, get, xr->stick_click));
    for (int button = 0; button < 4; button++)
        zsharp_xr_button(out, ZXR_A + button, bool_action(xr, get, xr->buttons[button]));
    if (state->vibration_serial[hand] != xr->vibration_seen[hand]) {
        xr->vibration_seen[hand] = state->vibration_serial[hand];
        XrHapticActionInfo haptic = {.type = XR_TYPE_HAPTIC_ACTION_INFO,
            .action = xr->haptic, .subactionPath = xr->hands[hand]};
        if (state->vibration[hand] > 0 && state->vibration_ms[hand] > 0) {
            XrHapticVibration vibration = {.type = XR_TYPE_HAPTIC_VIBRATION,
                .amplitude = state->vibration[hand], .frequency = XR_FREQUENCY_UNSPECIFIED,
                .duration = (XrDuration)(1000000.0 * state->vibration_ms[hand])};
            XR_TRY(xrApplyHapticFeedback(xr->session, &haptic, (const XrHapticBaseHeader *)&vibration));
        } else {
            XR_TRY(xrStopHapticFeedback(xr->session, &haptic));
        }
    }
    return 1;
}

int zsharp_game_xr_begin(ZSharpGameXR *xr, ZSharpXRState *state, char *error, size_t cap) {
    int result = poll_events(xr, error, cap);
    if (result != 1) return result;
    state->available = state->active = 1;
    state->focused = xr->focused;
    if (!xr->focused) {
        clear_controller(&state->hands[0]);
        clear_controller(&state->hands[1]);
    }
    if (!xr->running) {
        state->head.tracked = 0;
        SDL_Delay(8);
        return 1;
    }

    XrFrameWaitInfo wait = {.type = XR_TYPE_FRAME_WAIT_INFO};
    xr->frame = (XrFrameState){.type = XR_TYPE_FRAME_STATE};
    XR_TRY(xrWaitFrame(xr->session, &wait, &xr->frame));
    XrFrameBeginInfo begin = {.type = XR_TYPE_FRAME_BEGIN_INFO};
    XR_TRY(xrBeginFrame(xr->session, &begin));
    xr->begun = 1;

    XrViewLocateInfo locate = {.type = XR_TYPE_VIEW_LOCATE_INFO,
        .viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        .displayTime = xr->frame.predictedDisplayTime, .space = xr->space};
    XrViewState views = {.type = XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    xr->views[0] = xr->views[1] = (XrView){.type = XR_TYPE_VIEW};
    XR_TRY(xrLocateViews(xr->session, &locate, &views, 2, &count, xr->views));
    const XrViewStateFlags valid = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    xr->views_valid = count == 2 && (views.viewStateFlags & valid) == valid;
    XrSpaceLocation head = {.type = XR_TYPE_SPACE_LOCATION};
    XR_TRY(xrLocateSpace(xr->head, xr->space, xr->frame.predictedDisplayTime, &head));
    output_pose(&head, &state->head);
    if (!xr->focused) return 1;

    XrActiveActionSet active = {.actionSet = xr->actions, .subactionPath = XR_NULL_PATH};
    XrActionsSyncInfo sync = {.type = XR_TYPE_ACTIONS_SYNC_INFO, .countActiveActionSets = 1,
                             .activeActionSets = &active};
    XR_TRY(xrSyncActions(xr->session, &sync));
    return update_controller(xr, state, 0, error, cap) && update_controller(xr, state, 1, error, cap);
}

static XrResult end_frame(ZSharpGameXR *xr, const void *layer) {
    const XrCompositionLayerBaseHeader *layers[] = {layer};
    XrFrameEndInfo end = {.type = XR_TYPE_FRAME_END_INFO,
        .displayTime = xr->frame.predictedDisplayTime, .environmentBlendMode = xr->blend,
        .layerCount = layer ? 1 : 0, .layers = layer ? layers : NULL};
    xr->begun = 0;
    return xrEndFrame(xr->session, &end);
}

static int draw_eye(ZSharpGameXR *xr, int index, const ZSharpXRState *state, unsigned background,
                    XrCompositionLayerProjectionView *view, char *error, size_t cap) {
    XREye *eye = &xr->eyes[index];
    uint32_t image = 0;
    XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,
                                    .timeout = XR_INFINITE_DURATION};
    XR_TRY(xrAcquireSwapchainImage(eye->swapchain, &acquire, &image));
    XR_TRY(xrWaitSwapchainImage(eye->swapchain, &wait));
    int drawn = image < eye->image_count;
    if (!drawn) snprintf(error, cap, "Invalid eye image returned by the OpenXR runtime");
    if (drawn)
        drawn = zsharp_xr_gles_draw(xr->graphics, eye->images[image].image,
                                    eye->width, eye->height, &xr->views[index], state, background,
                                    error, cap);
    XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    XrResult result = xrReleaseSwapchainImage(eye->swapchain, &release);
    if (!drawn || !check(result, "Release headset eye image", error, cap)) return 0;
    *view = (XrCompositionLayerProjectionView){.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW,
        .pose = xr->views[index].pose, .fov = xr->views[index].fov,
        .subImage = {.swapchain = eye->swapchain, .imageRect.extent = {eye->width, eye->height}}};
    return 1;
}

int zsharp_game_xr_draw(ZSharpGameXR *xr, ZSharpGameVulkan *shared, const ZSharpXRState *state,
                        const ZSharpGameRenderFrame *frame, char *error, size_t cap) {
    xr->hover[0] = xr->hover[1] = 0;
    if (!xr->begun) return 1;
    if (!xr->frame.shouldRender || !xr->views_valid)
        return check(end_frame(xr, NULL), "Submit OpenXR frame without rendering", error, cap);

    ZSharpGameRenderFrame lit = *frame;
    const float yaw = state->rig_rotation[1] * 0.017453292519943295f;
    const float sine = sinf(yaw), cosine = cosf(yaw);
    lit.camera_x = state->head.position[0] * cosine + state->head.position[2] * sine + state->rig_position[0];
    lit.camera_y = state->head.position[1] + state->rig_position[1];
    lit.camera_z = state->head.position[2] * cosine - state->head.position[0] * sine + state->rig_position[2];
    zsharp_xr_gles_clear_scene(xr->graphics);
    if (!zsharp_game_vulkan_world(shared, &lit, zsharp_xr_gles_collect, xr->graphics, error, cap) ||
        !zsharp_xr_gles_point(xr->graphics, frame, state, xr->hover, error, cap)) {
        end_frame(xr, NULL);
        return 0;
    }
    XrCompositionLayerProjectionView views[2];
    for (int eye = 0; eye < 2; eye++) {
        if (!draw_eye(xr, eye, state, frame->background, &views[eye], error, cap)) {
            end_frame(xr, NULL);
            return 0;
        }
    }
    XrCompositionLayerProjection layer = {.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION,
                                         .space = xr->space, .viewCount = 2, .views = views};
    if (!check(end_frame(xr, &layer), "Submit stereo OpenXR frame", error, cap)) return 0;
    zsharp_player_report_ready();
    return 1;
}

static XrVector3f forward(XrQuaternionf q) {
    return (XrVector3f){-2.f * (q.x * q.z + q.w * q.y),
                        2.f * (q.w * q.x - q.y * q.z),
                        2.f * (q.x * q.x + q.y * q.y) - 1.f};
}

static XrPosef position_panel(const ZSharpGameXR *xr, const ZSharpXRState *state) {
    XrVector3f look = forward(xr->views[0].pose.orientation);
    float yaw = atan2f(-look.x, -look.z);
    return (XrPosef){
        .orientation = {.y = sinf(yaw * .5f), .w = cosf(yaw * .5f)},
        .position = {state->head.position[0] - 1.4f * sinf(yaw),
                     state->head.position[1] - .08f,
                     state->head.position[2] - 1.4f * cosf(yaw)}};
}

static int panel_pointer(const ZSharpXRHand *hand, const XrCompositionLayerQuad *quad,
                         float *u, float *v) {
    if (!hand->aim_tracked) return 0;
    const float *q = hand->aim_orientation;
    XrVector3f ray = forward((XrQuaternionf){q[0], q[1], q[2], q[3]});
    XrQuaternionf rotation = quad->pose.orientation;
    float sine = 2.f * rotation.y * rotation.w;
    float cosine = 1.f - 2.f * rotation.y * rotation.y;
    float facing = sine * ray.x + cosine * ray.z;
    if (facing >= -.0001f) return 0;
    XrVector3f offset = {hand->aim_position[0] - quad->pose.position.x,
                         hand->aim_position[1] - quad->pose.position.y,
                         hand->aim_position[2] - quad->pose.position.z};
    float distance = -(sine * offset.x + cosine * offset.z) / facing;
    if (distance < 0.f) return 0;
    *u = .5f + (cosine * (offset.x + distance * ray.x) -
                sine * (offset.z + distance * ray.z)) / quad->size.width;
    *v = .5f - (offset.y + distance * ray.y) / quad->size.height;
    return *u >= 0.f && *u < 1.f && *v >= 0.f && *v < 1.f;
}

typedef struct PanelUpload {
    GLuint source_texture;
    GLuint framebuffers[2];
} PanelUpload;

static int prepare_panel_upload(const XREye *panel, PanelUpload *upload, char *error, size_t cap) {
    glGenTextures(1, &upload->source_texture);
    glBindTexture(GL_TEXTURE_2D, upload->source_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)panel->format, (GLsizei)panel->width,
                 (GLsizei)panel->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(2, upload->framebuffers);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, upload->framebuffers[0]);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, upload->source_texture, 0);
    GLenum status = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    if (status == GL_FRAMEBUFFER_COMPLETE && glGetError() == GL_NO_ERROR) return 1;
    snprintf(error, cap, "Could not create the app panel framebuffer");
    return 0;
}

static int upload_panel(const XREye *panel, const SDL_Surface *surface,
                        const PanelUpload *upload, char *error, size_t cap) {
    uint32_t index = 0;
    XrSwapchainImageAcquireInfo acquire = {.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    XrSwapchainImageWaitInfo wait = {.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO,
                                    .timeout = XR_INFINITE_DURATION};
    XrSwapchainImageReleaseInfo release = {.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    XR_TRY(xrAcquireSwapchainImage(panel->swapchain, &acquire, &index));
    XR_TRY(xrWaitSwapchainImage(panel->swapchain, &wait));
    int ok = index < panel->image_count;
    if (ok) {
        /* Use the runtime image as a color attachment, which older runtimes
           support. SDL's top row becomes the GL texture's bottom row. */
        glBindTexture(GL_TEXTURE_2D, upload->source_texture);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, surface->pitch / 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, surface->w, surface->h,
                        GL_RGBA, GL_UNSIGNED_BYTE, surface->pixels);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, upload->framebuffers[0]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, upload->framebuffers[1]);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, panel->images[index].image, 0);
        ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (ok) glBlitFramebuffer(0, 0, surface->w, surface->h,
                                  0, surface->h, surface->w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        ok = glGetError() == GL_NO_ERROR && ok;
        glFlush();
    }
    int released = check(xrReleaseSwapchainImage(panel->swapchain, &release),
                         "Release app panel image", error, cap);
    if (!ok && released) snprintf(error, cap, "Could not upload the app panel");
    return ok && released;
}

enum { panel_keyboard_height = 202 };

typedef struct PanelKey {
    const char *label;
    const char *text;
    SDL_Keycode key;
} PanelKey;

static const char panel_key_rows[][13] = {
    "1234567890-@",
    "qwertyuiop/_",
    "asdfghjkl;'#",
    "zxcvbnm,.?!:"
};
static const PanelKey panel_actions[] = {
    {.label = "Shift"}, {.label = "Space", .text = " "},
    {.label = "Back", .key = SDLK_BACKSPACE}, {.label = "Enter", .key = SDLK_RETURN},
    {.label = "Hide"}
};

static SDL_FRect panel_key_bounds(int row, int column, int width, int height) {
    const int columns = row < 4 ? 12 : 5;
    const float span = (float)width / columns;
    return (SDL_FRect){column * span + 4.f, height - panel_keyboard_height + row * 40.f + 3.f,
                       span - 8.f, 34.f};
}

static void panel_key_label(const char *label, int shift, char output[8]) {
    snprintf(output, 8, "%s", label);
    if (shift && output[0] >= 'a' && output[0] <= 'z' && output[1] == '\0')
        output[0] -= 'a' - 'A';
}

static void draw_panel_keyboard(SDL_Renderer *renderer, int width, int height, int shift) {
    SDL_FRect backing = {0.f, height - panel_keyboard_height, (float)width, panel_keyboard_height};
    SDL_SetRenderDrawColor(renderer, 16, 22, 36, 255);
    SDL_RenderFillRect(renderer, &backing);
    for (int row = 0; row < 5; row++) {
        for (int column = 0; column < (row < 4 ? 12 : 5); column++) {
            SDL_FRect bounds = panel_key_bounds(row, column, width, height);
            char character[] = {row < 4 ? panel_key_rows[row][column] : '\0', '\0'};
            char label[8];
            panel_key_label(row < 4 ? character : panel_actions[column].label, shift, label);
            SDL_SetRenderDrawColor(renderer, row == 4 ? 50 : 36, 64, 104, 255);
            SDL_RenderFillRect(renderer, &bounds);
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderDebugText(renderer, bounds.x + (bounds.w - 8 * strlen(label)) * .5f,
                               bounds.y + 13.f, label);
        }
    }
}

static void press_panel_key(ZSharpAndroidWindow *window, float x, float y, int width,
                            int height, int *shift) {
    SDL_FPoint point = {x, y};
    for (int row = 0; row < 5; row++) {
        for (int column = 0; column < (row < 4 ? 12 : 5); column++) {
            SDL_FRect bounds = panel_key_bounds(row, column, width, height);
            if (!SDL_PointInRectFloat(&point, &bounds)) continue;
            char character[] = {row < 4 ? panel_key_rows[row][column] : '\0', '\0'};
            const PanelKey *key = row < 4 ? &(PanelKey){.text = character} : &panel_actions[column];
            if (key->text != NULL) {
                char text[8];
                panel_key_label(key->text, *shift, text);
                *shift = 0;
                zsharp_android_window_key(window, text, 0);
            } else if (key->key != 0) {
                zsharp_android_window_key(window, "", key->key);
            } else if (column == 0) {
                *shift = !*shift;
            } else {
                zsharp_android_window_tap(window, -1.f, -1.f);
            }
            return;
        }
    }
}

int zsharp_android_window_run_xr(ZSharpProgram *program, const char *root,
                                 ZSharpWindowCallback callback, void *user_data,
                                 char *error, size_t cap) {
    enum { width = 960, height = 600 };
    ZSharpGameXR *xr = NULL;
    SDL_Surface *surface = NULL;
    SDL_Renderer *renderer = NULL;
    PanelUpload upload = {0};
    ZSharpAndroidWindow *window = NULL;
    ZSharpXRState state = {0};
    uint64_t triggers[2] = {0};
    int cursor_x[2] = {-1, -1}, cursor_y[2] = {-1, -1};
    int placed = 0, ok = 0, exiting = 0, keyboard_visible = 0, shift = 0;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        snprintf(error, cap, "%s", SDL_GetError());
        return 0;
    }
    xr = create_session(width, height, error, cap);
    if (xr == NULL) goto done;
    surface = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32);
    if (surface != NULL) renderer = SDL_CreateSoftwareRenderer(surface);
    if (renderer == NULL) {
        snprintf(error, cap, "%s", SDL_GetError());
        goto done;
    }
    if (!prepare_panel_upload(&xr->panel, &upload, error, cap)) goto done;
    window = zsharp_android_window_open(program, root, callback, user_data, error, cap);
    if (window == NULL) goto done;
    XrCompositionLayerQuad quad = {
        .type = XR_TYPE_COMPOSITION_LAYER_QUAD, .space = xr->space,
        .eyeVisibility = XR_EYE_VISIBILITY_BOTH,
        .subImage = {.swapchain = xr->panel.swapchain, .imageRect.extent = {width, height}},
        .size = {1.15f, 1.15f * height / width}
    };
    while (!exiting && !zsharp_android_window_cancelled(window)) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_TERMINATING ||
                (event.type == SDL_EVENT_KEY_DOWN &&
                 (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_AC_BACK)))
                exiting = 1;
        }
        if (exiting) break;
        int frame = zsharp_game_xr_begin(xr, &state, error, cap);
        if (frame == 2) break;
        if (!frame) goto done;
        if (!xr->begun) continue;
        if (!xr->frame.shouldRender || !xr->views_valid) {
            if (!check(end_frame(xr, NULL), "Submit empty app frame", error, cap)) goto done;
            continue;
        }
        int repaint = !placed || zsharp_android_window_dirty(window);
        if (!placed) {
            quad.pose = position_panel(xr, &state);
            placed = 1;
        }
        for (int hand = 0; hand < 2; hand++) {
            const ZSharpXRHand *input = &state.hands[hand];
            float u, v;
            int pointing = state.focused && panel_pointer(input, &quad, &u, &v);
            int x = pointing ? (int)(u * width) : -1;
            int y = pointing ? (int)(v * height) : -1;
            repaint |= x != cursor_x[hand] || y != cursor_y[hand];
            cursor_x[hand] = x;
            cursor_y[hand] = y;
            if (pointing && input->pressed[ZXR_TRIGGER] != triggers[hand]) {
                if (keyboard_visible && y >= height - panel_keyboard_height)
                    press_panel_key(window, u * width, v * height, width, height, &shift);
                else
                    zsharp_android_window_tap(window, u * width, v * height);
                repaint = 1;
            }
            triggers[hand] = input->pressed[ZXR_TRIGGER];
            if (state.focused && (input->held[ZXR_B] || input->held[ZXR_Y])) exiting = 1;
        }
        int show_keyboard = zsharp_android_window_has_text_focus(window);
        repaint |= show_keyboard != keyboard_visible;
        keyboard_visible = show_keyboard;
        if (!keyboard_visible) shift = 0;
        if (repaint) {
            int app_height = keyboard_visible ? height - panel_keyboard_height : height;
            if (!zsharp_android_window_draw(window, renderer, width, app_height, 1.f)) {
                snprintf(error, cap, "%s", SDL_GetError());
                goto done;
            }
            if (keyboard_visible) draw_panel_keyboard(renderer, width, height, shift);
            for (int hand = 0; hand < 2; hand++) {
                if (cursor_x[hand] < 0) continue;
                SDL_FRect cursor = {cursor_x[hand] - 4.f, cursor_y[hand] - 4.f, 8.f, 8.f};
                SDL_SetRenderDrawColor(renderer, 25, 195, 255, 255);
                SDL_RenderFillRect(renderer, &cursor);
            }
            if (!SDL_RenderPresent(renderer)) {
                snprintf(error, cap, "%s", SDL_GetError());
                goto done;
            }
            if (!upload_panel(&xr->panel, surface, &upload, error, cap)) goto done;
        }
        if (!check(end_frame(xr, &quad), "Submit OpenXR app panel", error, cap)) goto done;
        zsharp_player_report_ready();
    }
    ok = 1;
done:
    if (window != NULL && !zsharp_android_window_close(window, error, cap)) ok = 0;
    if (xr != NULL) {
        glDeleteFramebuffers(2, upload.framebuffers);
        glDeleteTextures(1, &upload.source_texture);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    zsharp_game_xr_destroy(xr);
    SDL_Quit();
    return ok;
}

size_t zsharp_game_xr_hovered_button(const ZSharpGameXR *xr, int hand) {
    return hand >= 0 && hand < 2 ? xr->hover[hand] : 0;
}

void zsharp_game_xr_destroy(ZSharpGameXR *xr) {
    if (!xr) return;
    if (xr->begun) end_frame(xr, NULL);
    if (xr->graphics) glFinish();
    if (xr->panel.swapchain) xrDestroySwapchain(xr->panel.swapchain);
    free(xr->panel.images);
    for (int i = 0; i < 2; i++) {
        if (xr->eyes[i].swapchain) xrDestroySwapchain(xr->eyes[i].swapchain);
        free(xr->eyes[i].images);
        if (xr->aim_space[i]) xrDestroySpace(xr->aim_space[i]);
        if (xr->grip_space[i]) xrDestroySpace(xr->grip_space[i]);
    }
    if (xr->head) xrDestroySpace(xr->head);
    if (xr->space) xrDestroySpace(xr->space);
    if (xr->session) xrDestroySession(xr->session);
    if (xr->actions) xrDestroyActionSet(xr->actions);
    if (xr->instance) xrDestroyInstance(xr->instance);
    zsharp_xr_gles_destroy(xr->graphics);
    if (xr->activity) {
        JNIEnv *env = SDL_GetAndroidJNIEnv();
        if (env) (*env)->DeleteGlobalRef(env, xr->activity);
    }
    free(xr);
}
