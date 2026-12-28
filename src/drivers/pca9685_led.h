#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <zephyr/device.h>

#define PCA9685_BULBS_PER_CHIP 5

/* Set one bulb's color. bulb: 0..PCA9685_BULBS_PER_CHIP-1, colors 0-255.
 * Returns 0, -EINVAL for a bad bulb number, or a negative I2C error. */
int pca9685_set_rgb(const struct device *dev, uint8_t bulb,
                    uint8_t r, uint8_t g, uint8_t b);   
                    
/* Put the chip to sleep (oscillator stopped, all outputs off, very low power)
 * or wake it, resuming the previous colors. Returns 0 or a negative I2C error. */
int pca9685_set_power(const struct device *dev, bool on);