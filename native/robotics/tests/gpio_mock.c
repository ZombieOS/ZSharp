/* Build this translation unit alone. Replace every path to hardware at
 * compile time so even a test run on a Pi never opens its GPIO controller. */
#define _POSIX_C_SOURCE 200809L
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

enum scenario { OK, WRONG_BOARD, NO_ACCESS, WRONG_CHIP, WRONG_NAME, BUSY,
                REQUEST_RACE, SET_ERROR, INTERRUPT };
static enum scenario mode;
static int chip = -1, line = -1, chip_opens, requests, writes, level = -1;
static int sleeps;
static struct timespec deadline;

static int fixture_fd(void) {
    int fds[2];
    assert(pipe(fds) == 0);
    assert(close(fds[1]) == 0);
    return fds[0];
}

static int fake_open(const char *file, int flags) {
    assert(flags & O_CLOEXEC);
    if (!strcmp(file, "/proc/device-tree/compatible")) {
        int fds[2];
        assert(pipe(fds) == 0);
        const char *id = mode == WRONG_BOARD ? "raspberrypi,model-zero-2-w-other"
                                             : "raspberrypi,model-zero-2-w";
        ssize_t n = (ssize_t)strlen(id) + 1;
        assert(write(fds[1], id, n) == n);
        close(fds[1]);
        return fds[0];
    }
    assert(!strcmp(file, "/dev/gpiochip0"));
    ++chip_opens;
    if (mode == NO_ACCESS) {
        errno = EACCES;
        return -1;
    }
    chip = fixture_fd();
    return chip;
}

static int fake_ioctl(int fd, unsigned long cmd, void *arg) {
    if (cmd == GPIO_V2_LINE_SET_VALUES_IOCTL) {
        struct gpio_v2_line_values *value = arg;
        assert(fd == line && fcntl(fd, F_GETFD) >= 0);
        assert(value->mask == 1 && value->bits <= 1);
        ++writes;
        if (value->bits && mode == SET_ERROR) {
            errno = EIO;
            return -1;
        }
        level = (int)value->bits;
        return 0;
    }
    assert(fd == chip && fcntl(fd, F_GETFD) >= 0);
    if (cmd == GPIO_GET_CHIPINFO_IOCTL) {
        struct gpiochip_info *info = arg;
        strcpy(info->name, "gpiochip0");
        strcpy(info->label, mode == WRONG_CHIP ? "unrelated" : "pinctrl-bcm2835");
        info->lines = 54;
    } else if (cmd == GPIO_V2_GET_LINEINFO_IOCTL) {
        struct gpio_v2_line_info *info = arg;
        assert(info->offset == 17);
        strcpy(info->name, mode == WRONG_NAME ? "GPIO18" : "GPIO17");
        info->flags = mode == BUSY ? GPIO_V2_LINE_FLAG_USED : 0;
    } else {
        struct gpio_v2_line_request *req = arg;
        assert(cmd == GPIO_V2_GET_LINE_IOCTL);
        assert(req->num_lines == 1 && req->offsets[0] == 17);
        assert(req->config.flags == GPIO_V2_LINE_FLAG_OUTPUT);
        assert(req->config.num_attrs == 1 && req->config.attrs[0].mask == 1);
        assert(req->config.attrs[0].attr.id == GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES);
        assert(req->config.attrs[0].attr.values == 0);
        ++requests;
        if (mode == REQUEST_RACE) {
            errno = EBUSY;
            return -1;
        }
        level = 0;
        req->fd = line = fixture_fd();
    }
    return 0;
}

static int fake_clock(clockid_t clock_id, struct timespec *now) {
    assert(clock_id == CLOCK_MONOTONIC);
    *now = (struct timespec){.tv_sec = 10, .tv_nsec = 990000000};
    return 0;
}

static int fake_sleep(clockid_t clock_id, int flags, const struct timespec *until,
                      struct timespec *left) {
    assert(clock_id == CLOCK_MONOTONIC && flags == TIMER_ABSTIME && !left);
    deadline = *until;
    ++sleeps;
    if (mode == INTERRUPT) {
        assert(raise(SIGINT) == 0);
        return EINTR;
    }
    return 0;
}

#define open fake_open
#define ioctl fake_ioctl
#define clock_gettime fake_clock
#define clock_nanosleep fake_sleep
#include "../gpio_linux.c"

static void assert_released(void) {
    assert(level == 0);
    assert(fcntl(line, F_GETFD) == -1 && errno == EBADF);
    assert(fcntl(chip, F_GETFD) == -1 && errno == EBADF);
    assert(rz_gpio_close() == 0);
}

#ifdef RZVM_INTEGRATION
#undef open
#undef ioctl
#undef clock_gettime
#undef clock_nanosleep
#define main rz_led_main
#include "../main.c"
#undef main

int main(int argc, char **argv) {
    assert(argc == 3);
    char *args[] = {"rzvm", "simulate", argv[1], "--gpio17", NULL};
    assert(rz_led_main(3, args) == 0 && chip_opens == 0);
    args[1] = "run";
    assert(rz_led_main(3, args) != 0 && chip_opens == 0);
    assert(rz_led_main(4, args) == 0);
    assert(requests == 1 && writes == 11 && sleeps == 200);
    assert_released();
    args[2] = argv[2];
    mode = SET_ERROR;
    assert(rz_led_main(4, args) == 1 && requests == 2);
    assert_released();
    mode = INTERRUPT;
    assert(rz_led_main(4, args) == 1 && requests == 3);
    assert_released();
    puts("GPIO17 CLI checks passed");
    return 0;
}
#else
int main(void) {
    /* Called after the backend's atexit handler (last registered runs first). */
    assert(atexit(assert_released) == 0);
    assert(rz_gpio_set(1) < 0 && rz_gpio_sleep(1) < 0);
    mode = WRONG_BOARD;
    assert(rz_gpio_open() < 0 && chip_opens == 0);
    for (mode = NO_ACCESS; mode <= BUSY; ++mode) {
        assert(rz_gpio_open() < 0 && requests == 0);
    }
    mode = REQUEST_RACE;
    assert(rz_gpio_open() < 0 && requests == 1 && writes == 0);
    mode = OK;
    assert(rz_gpio_open() == 0 && level == 0);
    assert(rz_gpio_set(1) == 0 && level == 1);
    assert(rz_gpio_sleep(51) == 0 && sleeps == 3);
    assert(deadline.tv_sec == 11 && deadline.tv_nsec == 41000000);
    assert(rz_gpio_set(0) == 0 && level == 0);
    assert(rz_gpio_set(1) == 0 && level == 1);
    assert(rz_gpio_close() == 0 && writes == 4);
    assert_released();

    assert(rz_gpio_open() == 0 && rz_gpio_set(2) < 0);
    assert_released();
    assert(rz_gpio_open() == 0 && rz_gpio_sleep(-1) < 0);
    assert_released();
    mode = SET_ERROR;
    assert(rz_gpio_open() == 0 && rz_gpio_set(1) < 0);
    assert_released();

    mode = INTERRUPT;
    struct sigaction before, after;
    assert(sigaction(SIGINT, NULL, &before) == 0);
    assert(rz_gpio_open() == 0 && rz_gpio_set(1) == 0);
    assert(rz_gpio_sleep(1000) < 0 && sleeps == 4);
    assert_released();
    assert(sigaction(SIGINT, NULL, &after) == 0);
    assert(after.sa_handler == before.sa_handler);
    mode = OK;
    assert(rz_gpio_open() == 0 && rz_gpio_set(1) == 0);
    assert(raise(SIGTERM) == 0 && rz_gpio_set(1) < 0);
    assert_released();
    assert(rz_gpio_open() == 0 && rz_gpio_set(1) == 0);
    assert(raise(SIGHUP) == 0 && rz_gpio_close() < 0);
    assert_released();
    assert(rz_gpio_open() == 0 && rz_gpio_set(1) == 0);
    puts("GPIO17 mock checks passed");
    return 0;
}
#endif
