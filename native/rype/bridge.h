#ifndef ZSHARP_RYPE_BRIDGE_H
#define ZSHARP_RYPE_BRIDGE_H

#include <stdint.h>

/* The desktop host sets this once before launching any threads or scripts. */
void zsharp_rype_initialize(int beta_updates);
int zsharp_rype_active(void);
int zsharp_rype_remainder(const char *digits, uint32_t divisor, uint32_t *result);
#endif
