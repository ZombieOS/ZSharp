/* Linux GPIO character device v2, available from kernel 5.10. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "gpio_linux.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

enum { LED_OFFSET = 17 };

static int line_fd = -1;
static volatile sig_atomic_t interrupted;
static const int stop_signals[] = {SIGINT, SIGTERM, SIGHUP};
#define STOP_COUNT (sizeof(stop_signals) / sizeof(stop_signals[0]))
static struct sigaction previous[STOP_COUNT];
static size_t installed;

static void stop_requested(int sig) {
    interrupted = sig;
}

static int write_value(int high) {
    /* Bit zero names the first requested line, regardless of its GPIO offset. */
    struct gpio_v2_line_values value = {.mask = 1, .bits = high ? 1u : 0u};
    int rc;
    do {
        rc = ioctl(line_fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &value);
    } while (rc < 0 && errno == EINTR && !high);
    return rc;
}

int rz_gpio_close(void) {
    int error = 0;
    if (line_fd >= 0) {
        if (write_value(0) < 0) error = errno;
        if (close(line_fd) < 0 && !error) error = errno;
        line_fd = -1;
    }
    while (installed) {
        --installed;
        if (sigaction(stop_signals[installed], &previous[installed], NULL) < 0 &&
            !error) error = errno;
    }
    if (error) fprintf(stderr, "rZVM: GPIO17 cleanup failed (%s)\n", strerror(error));
    if (interrupted) {
        interrupted = 0;
        fprintf(stderr, "rZVM: LED test interrupted\n");
        return -1;
    }
    return error ? -1 : 0;
}

static void close_at_exit(void) {
    rz_gpio_close();
}

static int fail(const char *message, int error) {
    rz_gpio_close();
    if (error) fprintf(stderr, "rZVM: %s (%s)\n", message, strerror(error));
    else fprintf(stderr, "rZVM: %s\n", message);
    return -1;
}

static int zero_two_w(void) {
    /* First compatible entry is the exact machine ID, including the NUL.
     * The human-readable model often also contains a revision suffix. */
    static const char machine[] = "raspberrypi,model-zero-2-w";
    char id[sizeof(machine)];
    int fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, id, sizeof(id));
    close(fd);
    return n == (ssize_t)sizeof(id) && !memcmp(id, machine, sizeof(id));
}

static int request_led(int chip_fd) {
    struct gpiochip_info chip = {0};
    struct gpio_v2_line_info line = {.offset = LED_OFFSET};
    if (ioctl(chip_fd, GPIO_GET_CHIPINFO_IOCTL, &chip) < 0)
        return fail("cannot inspect gpiochip0", errno);
    if (strncmp(chip.name, "gpiochip0", sizeof(chip.name)) ||
        strncmp(chip.label, "pinctrl-bcm2835", sizeof(chip.label)) ||
        chip.lines <= LED_OFFSET)
        return fail("unexpected GPIO controller on /dev/gpiochip0", 0);
    if (ioctl(chip_fd, GPIO_V2_GET_LINEINFO_IOCTL, &line) < 0)
        return fail("cannot inspect GPIO17 using the Linux GPIO v2 API", errno);
    if (strncmp(line.name, "GPIO17", sizeof(line.name)))
        return fail("gpiochip0 line 17 is not labeled GPIO17", 0);
    if (line.flags & GPIO_V2_LINE_FLAG_USED)
        return fail("GPIO17 is already in use", 0);

    /* Request ownership, direction and initial level in one operation. */
    struct gpio_v2_line_request req = {
        .offsets = {LED_OFFSET},
        .consumer = "rZVM LED",
        .config = {
            .flags = GPIO_V2_LINE_FLAG_OUTPUT,
            .num_attrs = 1,
            .attrs = {{.attr = {.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES,
                                .values = 0}, .mask = 1}}
        },
        .num_lines = 1
    };
    if (ioctl(chip_fd, GPIO_V2_GET_LINE_IOCTL, &req) < 0)
        return fail("cannot request GPIO17 as an output", errno);
    line_fd = req.fd;
    return 0;
}

int rz_gpio_open(void) {
    static int registered;
    if (line_fd >= 0) return fail("GPIO17 already open", 0);
    if (!zero_two_w()) return fail("this preview requires a Raspberry Pi Zero 2 W", 0);
    if (!registered) {
        if (atexit(close_at_exit)) return fail("cannot register GPIO17 cleanup", 0);
        registered = 1;
    }
    struct sigaction action = {.sa_handler = stop_requested};
    sigemptyset(&action.sa_mask);
    for (; installed < STOP_COUNT; ++installed) {
        if (sigaction(stop_signals[installed], &action, &previous[installed]) < 0)
            return fail("cannot install GPIO17 stop handler", errno);
    }
    int chip_fd = open("/dev/gpiochip0", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (chip_fd < 0)
        return fail("cannot open /dev/gpiochip0 (check your GPIO permissions)", errno);
    int result = request_led(chip_fd);
    close(chip_fd);
    if (interrupted) return rz_gpio_close();
    return result;
}

int rz_gpio_set(int high) {
    if (line_fd < 0) return fail("GPIO17 is closed", 0);
    if (high != 0 && high != 1) return fail("expected a GPIO17 value of 0 or 1", 0);
    if (interrupted) return rz_gpio_close();
    if (write_value(high) < 0) return fail("cannot set GPIO17", errno);
    return interrupted ? rz_gpio_close() : 0;
}

int rz_gpio_sleep(int milliseconds) {
    if (line_fd < 0) return fail("GPIO17 is closed", 0);
    if (milliseconds < 0) return fail("negative LED delay", 0);
    struct timespec next;
    if (clock_gettime(CLOCK_MONOTONIC, &next) < 0)
        return fail("cannot read monotonic clock", errno);
    /* Bound the gap if a signal arrives between checking the flag and
     * entering the sleep syscall. Absolute times avoid accumulating drift. */
    while (milliseconds && !interrupted) {
        int step = milliseconds > 25 ? 25 : milliseconds;
        milliseconds -= step;
        next.tv_nsec += step * 1000000L;
        if (next.tv_nsec >= 1000000000L) {
            next.tv_nsec -= 1000000000L;
            ++next.tv_sec;
        }
        int rc;
        do {
            rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        } while (rc == EINTR && !interrupted);
        if (rc && !interrupted) return fail("LED delay failed", rc);
    }
    return interrupted ? rz_gpio_close() : 0;
}
