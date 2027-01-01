#include "gpio_linux.h"
#include "loader.h"
#include <stdio.h>
#include <string.h>

static int usage(int rc) {
    fprintf(rc ? stderr : stdout,
#ifdef RZVM_BYTECODE_ONLY
        "Usage: rzvm-tiny simulate FILE.zbc\n"
        "       rzvm-tiny run FILE.zbc --gpio17\n"
#else
        "Usage: rzvm simulate FILE.zsharp|FILE.zbc\n"
        "       rzvm run FILE.zsharp|FILE.zbc --gpio17\n"
#endif
        "Simulation never requests hardware. Only run your own programs.\n"
        "The GPIO17 option is for a resistor-limited indicator LED on a Pi Zero 2 W.\n");
    return rc;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1],"--version")) {
        puts("rZVM LED preview 0.1.0 (Pi Zero 2 W)");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1],"--help")) return usage(0);
    int simulate = argc == 3 && !strcmp(argv[1],"simulate");
    int drive = argc == 4 && !strcmp(argv[1],"run") && !strcmp(argv[3],"--gpio17");
    if (!drive && !simulate) return usage(2);
    RzSchedule plan = {0};
    if (!rz_load(argv[2], &plan)) return 1;
    if (simulate) puts("Simulation only. No GPIO access.");
    else if (rz_gpio_open() < 0) return 1;
    unsigned elapsed = 0;
    for (size_t i = 0; i < plan.bytes; i += 3) {
        unsigned kind = plan.events[i];
        int delay = plan.events[i+1] + 256*plan.events[i+2];
        if (kind == 2) {
            if (drive && rz_gpio_sleep(delay) < 0) goto failed;
            elapsed += (unsigned)delay;
        } else if (kind <= 1) {
            if (drive && rz_gpio_set((int)kind) < 0) goto failed;
            if (simulate) printf("%5u ms  GPIO17 %s\n", elapsed, kind ? "ON" : "OFF");
        } else goto failed;
    }
    if (drive && rz_gpio_close() < 0) return 1;
    printf("%5u ms  End (GPIO17 low before release)\n",elapsed);
    return 0;
failed:
    if (drive) rz_gpio_close();
    return 1;
}
