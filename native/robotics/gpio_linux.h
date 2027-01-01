#ifndef RZVM_GPIO_LINUX_H
#define RZVM_GPIO_LINUX_H

/* Single-threaded Raspberry Pi Zero 2 W LED preview. Only BCM17 (pin 11).
 * Open requests the line low. Close drives it low before releasing ownership.
 * Stop on any negative return. Set and sleep require an open session.
 * Close is safe to repeat. Only 0 and 1 are accepted for high. */
int rz_gpio_open(void);
int rz_gpio_set(int high);
int rz_gpio_sleep(int milliseconds);
int rz_gpio_close(void);

#endif
