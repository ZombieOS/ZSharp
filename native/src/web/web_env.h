#ifndef ZSHARP_WEB_ENV_H
#define ZSHARP_WEB_ENV_H

#include <stddef.h>
#include <string.h>

static inline int zsharp_env_extension(const char *name) {
    return name[0] == '.' && (name[1] == 'e' || name[1] == 'E') &&
           (name[2] == 'n' || name[2] == 'N') && (name[3] == 'v' || name[3] == 'V');
}

static inline int zsharp_dotenv_name(const char *name) {
    for (const char *dot = strchr(name, '.'); dot; dot = strchr(dot + 1, '.')) {
        if (zsharp_env_extension(dot) && (dot[4] == '.' || dot[4] == 0)) return 1;
    }
    return 0;
}

int zsharp_env_get(const char *root, const char *name, const char *file,
                   char **value, char *error, size_t error_size);

#endif
