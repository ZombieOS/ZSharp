#ifndef ZSHARP_HARDWARE_STATS_H
#define ZSHARP_HARDWARE_STATS_H

#include <stddef.h>

typedef struct ZSharpHardwareStats ZSharpHardwareStats;

/* Share one sampler across a VM's worker threads. No polling runs between
 * reads. Release it after all workers have returned. */
ZSharpHardwareStats *zsharp_hardware_create(void);
void zsharp_hardware_free(ZSharpHardwareStats *stats);

/* Read from a script worker, never the window event thread. Values are
 * decimal integers or an uppercase language code. Unavailable counters,
 * warming rate samples and invalid arguments return 0 and an empty string. */
int zsharp_hardware_read(ZSharpHardwareStats *stats, const char *field,
                         char *out, size_t size);

#endif
