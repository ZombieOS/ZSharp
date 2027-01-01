#include "bridge.h"
#include "ZvmTrials.native.h"

#include <limits.h>
#include <string.h>

#ifdef ZSHARP_RYPE_BETA
static int beta_enabled;
#endif

void zsharp_rype_initialize(int beta_updates) {
#ifdef ZSHARP_RYPE_BETA
    beta_enabled = beta_updates == 1;
#else
    (void)beta_updates;
#endif
}

int zsharp_rype_active(void) {
#ifdef ZSHARP_RYPE_BETA
    return beta_enabled;
#else
    return 1; /* Explicit, unlabelled developer comparison builds. */
#endif
}

int zsharp_rype_remainder(const char *digits, uint32_t divisor, uint32_t *result) {
    if (!zsharp_rype_active()) return 0;
    size_t length = strlen(digits);
#ifdef ZSHARP_RYPE_BETA
    /* Wait for three full 16-digit blocks to amortize the RYPE call
     * on both Windows and Linux. Keep wider divisors in decimal.c. */
    if (length < 48 || divisor > INT32_MAX) return 0;
#endif
    int64_t value;
    if (rype_native_Remainder(digits, length, divisor, &value) != RYPE_NATIVE_OK ||
        value < 0 || (uint64_t)value >= divisor) return 0;
    *result = (uint32_t)value;
    return 1;
}
