#pragma once

#include <stdbool.h>
#include <stdint.h>

/* LED power domains: one per PCA9685 chip, numbered in bulb-chips order
 * (domain 0 = first chip, bulbs 0-4; domain 1 = second chip, bulbs 5-9).
 * bulb_mgr.c checks at build time that the devicetree has this many chips. */
#define LED_POWER_DOMAINS 2

/* Switch one LED power domain: false = chip asleep, true = awake.
 * Called ONLY by the SCMI platform (power protocol); nothing else may
 * change LED power. Returns 0, -EINVAL for a bad domain, or a negative error.
 * Implemented in bulb_mgr.c (which owns the chip list); tests provide a fake. */
int led_power_hw_set(uint8_t domain, bool on);
