#include "ZvmTrials.native.h"
#include "../../native/rype/bridge.h"
#include <inttypes.h>
#include <stdlib.h>

#include <stdio.h>
#include <string.h>

/* A fallback can produce the correct answer even if an export is broken.
 * Exercise both exports directly before timing the normal VM entry points. */
int main(void) {
#ifdef ZSHARP_RYPE_BETA
    uint32_t remainder = 42;
    const char *large = "1234567890123456" "1234567890123456" "1234567890123456";
    if (zsharp_rype_active() || zsharp_rype_remainder(large, 1000003, &remainder)) return 2;
    zsharp_rype_initialize(1);
    if (!zsharp_rype_active() || !zsharp_rype_remainder(large, 1000003, &remainder) ||
        remainder != 344568 ||
        !zsharp_rype_remainder(large, INT32_MAX, &remainder) ||
        remainder != 1760858690) return 3;
    if (zsharp_rype_remainder("1234567890123456", 7, &remainder) ||
        zsharp_rype_remainder("1234567890123456789", 7, &remainder) ||
        zsharp_rype_remainder(large + 1, 7, &remainder) ||
        zsharp_rype_remainder(large, 0, &remainder) ||
        zsharp_rype_remainder(large, INT32_MAX + 1u, &remainder) ||
        zsharp_rype_remainder(large, UINT32_MAX, &remainder) ||
        zsharp_rype_remainder("1234567890123456" "1234567890123456" "123456789012345x",
                              7, &remainder)) return 4;
    zsharp_rype_initialize(0);
    if (zsharp_rype_active() || zsharp_rype_remainder(large, 1000003, &remainder)) return 5;
#endif
    static const struct {
        const char *operation, *left, *right, *expected;
    } cases[] = {
        {"Remainder", "1234567890123456789", "1000003", "897499"},
        {"Remainder", "-4294967294999999999", "-4294967295", "-4294967294"},
        {"Remainder", "-21", "7", "0"},
        {"Remainder", "11", "0", NULL},
        {"Remainder", "11", "4294967296", NULL},
        {"Remainder", "1.5", "2", NULL},
        {"UtcSeconds", "0001-01-01", "00:00:00", "-62135596800"},
        {"UtcSeconds", "1970-01-01", "00:00:00", "0"},
        {"UtcSeconds", "2000-02-29", "00:00:00", "951782400"},
        {"UtcSeconds", "9999-12-31", "23:59:59", "253402300799"},
        {"UtcSeconds", "1900-02-29", "00:00:00", NULL},
        {"UtcSeconds", "1980-12-31", "24:00:00", NULL},
        {"UtcSeconds", "2000-01-0x", "00:00:00", NULL},
        {"UtcSeconds", "1/1/26", "00:00", NULL},
    };
    char out[32];
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int64_t value;
        int status = !strcmp(cases[i].operation,"Remainder")
            ? rype_native_Remainder(cases[i].left, strlen(cases[i].left), strtoll(cases[i].right, NULL, 10), &value)
            : rype_native_UtcSeconds(cases[i].left, strlen(cases[i].left), cases[i].right, strlen(cases[i].right), &value);
        int ok = status == RYPE_NATIVE_OK;
        if (ok) snprintf(out, sizeof(out), "%" PRId64, value);
        else if (status != RYPE_NATIVE_NIL) return 1;
        if (cases[i].expected ? !ok || strcmp(out, cases[i].expected) : ok) {
            fprintf(stderr, "%s trial failed for %s, %s\n",
                    cases[i].operation, cases[i].left, cases[i].right);
            return 1;
        }
    }
    if (rype_native_Remainder("7", 1, 5, NULL) != RYPE_NATIVE_ARGUMENT) return 1;
    return 0;
}
