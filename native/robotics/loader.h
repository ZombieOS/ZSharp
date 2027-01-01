#ifndef RZVM_LOADER_H
#define RZVM_LOADER_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t events[3 * 512];
    size_t bytes;
} RzSchedule;

/* No hardware access. Success means the entire run has already been
 * interpreted with bounded time, storage and number of output events. */
int rz_load(const char *path, RzSchedule *out);
#endif
