#ifndef ZSHARP_ANDROID_OPENXR
#include "projects/settings.h"

#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Return the parser's normalized identity as UTF-8, without JNI modified UTF-8
 * conversion. A leading zero identifies an error instead of a project ID. */
JNIEXPORT jbyteArray JNICALL
Java_com_zombieos_zsharp_mobile_SourceMetadata_parse(JNIEnv *env, jclass type, jbyteArray input) {
    (void)type;
    if (input == NULL) return NULL;
    jsize length = (*env)->GetArrayLength(env, input);
    if (length < 1 || length > 1024 * 1024) return NULL;
    char *source = malloc((size_t)length + 1);
    if (!source) return NULL;
    (*env)->GetByteArrayRegion(env, input, 0, length, (jbyte *)source);
    if ((*env)->ExceptionCheck(env) || memchr(source, 0, (size_t)length)) {
        free(source);
        return NULL;
    }
    source[length] = 0;
    ZSharpDiagnostic diagnostic = {0};
    ZSharpSettings settings;
    char error[1024] = {0};
    int parsed = zsharp_settings_parse_source(source, &settings, &diagnostic, error, sizeof(error));
    free(source);
    if (!parsed) {
        if (*diagnostic.message)
            snprintf(error, sizeof(error), "project.zsettings:%u:%u: %.900s",
                     diagnostic.line, diagnostic.column, diagnostic.message);
        jsize n = (jsize)strlen(error);
        jbyteArray response = (*env)->NewByteArray(env, n + 1);
        if (response) (*env)->SetByteArrayRegion(env, response, 1, n, (const jbyte *)error);
        return response;
    }

    char version[48];
    snprintf(version, sizeof(version), "%u.%u.%u.%u", settings.version[0],
             settings.version[1], settings.version[2], settings.version[3]);
    const char *fields[] = {settings.project_id, version, settings.project_name};
    jsize total = 0;
    for (size_t i = 0; i < 3; ++i) total += (jsize)strlen(fields[i]) + (i < 2);
    jbyteArray response = (*env)->NewByteArray(env, total);
    jsize offset = 0;
    for (size_t i = 0; response && i < 3; ++i) {
        jsize n = (jsize)strlen(fields[i]) + (i < 2);
        (*env)->SetByteArrayRegion(env, response, offset, n, (const jbyte *)fields[i]);
        if ((*env)->ExceptionCheck(env)) break;
        offset += n;
    }
    zsharp_settings_free(&settings);
    return response;
}
#endif
