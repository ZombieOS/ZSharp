#include "player_runtime.h"
#include "game/game_addons.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void report_error(const char *message) {
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    jobject activity = SDL_GetAndroidActivity();
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", message);
    if (env != NULL && activity != NULL) {
        jclass type = (*env)->GetObjectClass(env, activity);
        if (type != NULL) {
            jmethodID method = (*env)->GetMethodID(
                env, type, "reportLaunchError", "([B)V");
            if (method != NULL) {
                jsize length = (jsize)strlen(message);
                jbyteArray text = (*env)->NewByteArray(env, length);
                if (text != NULL) {
                    (*env)->SetByteArrayRegion(env, text, 0, length, (const jbyte *)message);
                    if (!(*env)->ExceptionCheck(env))
                        (*env)->CallVoidMethod(env, activity, method, text);
                    (*env)->DeleteLocalRef(env, text);
                }
            }
            (*env)->DeleteLocalRef(env, type);
        }
        (*env)->DeleteLocalRef(env, activity);
        if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    }
}

static int ready_reported;

static int set_addon_home(const char *files_directory) {
    char addon_home[4096];
    if (files_directory == NULL || files_directory[0] != '/') return 0;
    int length = snprintf(addon_home, sizeof(addon_home), "%s/game-addons", files_directory);
    return length > 0 && (size_t)length < sizeof(addon_home) &&
           setenv("ZSHARP_ADDON_HOME", addon_home, 1) == 0;
}

JNIEXPORT jbyteArray JNICALL
Java_com_zombieos_zsharp_mobile_MainActivity_installGameAddon(
    JNIEnv *env, jclass activity, jstring archive_path, jstring files_directory) {
    const char *archive = NULL;
    const char *directory = NULL;
    ZSharpPackageInfo info = {0};
    char response[2048] = {0};
    jbyteArray result = NULL;
    (void)activity;

    if (!archive_path || !files_directory) {
        snprintf(response + 1, sizeof(response) - 1, "Could not open the selected add-on.");
        goto respond;
    }
    archive = (*env)->GetStringUTFChars(env, archive_path, NULL);
    if (!archive) goto respond;
    directory = (*env)->GetStringUTFChars(env, files_directory, NULL);
    if (!directory) goto respond;
    if (!set_addon_home(directory)) {
        snprintf(response + 1, sizeof(response) - 1, "Could not set the app's add-on directory.");
        goto respond;
    }
    if (zsharp_addon_install(archive, &info, response + 1, sizeof(response) - 1)) {
        response[0] = 1;
        snprintf(response + 1, sizeof(response) - 1,
            info.kind == ZSHARP_PACKAGE_MOD ? "Saved mod %s for %s." : "Installed DLC %s for %s.",
            info.project_id, info.target_game_id);
    } else if (!response[1]) {
        snprintf(response + 1, sizeof(response) - 1, "Could not verify the add-on.");
    }
respond:
    zsharp_package_info_free(&info);
    if (directory) (*env)->ReleaseStringUTFChars(env, files_directory, directory);
    if (archive) (*env)->ReleaseStringUTFChars(env, archive_path, archive);
    if (!(*env)->ExceptionCheck(env)) {
        jsize length = (jsize)(1 + strlen(response + 1));
        result = (*env)->NewByteArray(env, length);
        if (result) (*env)->SetByteArrayRegion(env, result, 0, length, (const jbyte *)response);
    }
    return result;
}

void zsharp_player_report_ready(void) {
    JNIEnv *env;
    jobject activity;
    if (ready_reported) return;
    env = SDL_GetAndroidJNIEnv();
    activity = SDL_GetAndroidActivity();
    if (env == NULL || activity == NULL) return;
    jclass type = (*env)->GetObjectClass(env, activity);
    if (type != NULL) {
        jmethodID method = (*env)->GetMethodID(env, type, "reportLaunchSuccess", "()V");
        if (method != NULL) {
            (*env)->CallVoidMethod(env, activity, method);
            ready_reported = !(*env)->ExceptionCheck(env);
        }
        (*env)->DeleteLocalRef(env, type);
    }
    (*env)->DeleteLocalRef(env, activity);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
}

int main(int argc, char **argv) {
    char error[2048] = {0};
    ZSharpPackageKind kind;
    ready_reported = 0;
    SDL_SetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, "1");
    const int source_package = argc == 6 && strcmp(argv[5], "source") == 0;
    if ((!source_package && argc != 5) || (strcmp(argv[4], "1") != 0 && strcmp(argv[4], "2") != 0)) {
        report_error("Choose a .zapp or .zgame in the Z# Player first.");
        return 1;
    }
    kind = argv[4][0] == '1' ? ZSHARP_PACKAGE_APP : ZSHARP_PACKAGE_GAME;
    const char *storage = SDL_GetAndroidInternalStoragePath();
    if (storage != NULL) {
        setenv("XDG_DATA_HOME", storage, 0);
        set_addon_home(storage);
    }
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
    if (!zsharp_player_launch(argv[1], argv[2], argv[3], kind, source_package, error, sizeof(error))) {
        report_error(error[0] != '\0' ? error : "The package could not start.");
        return 1;
    }
    zsharp_player_report_ready();
    return 0;
}
