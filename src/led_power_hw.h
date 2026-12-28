#pragma once

#include <stdbool.h>

/* Switch the LED chips' power domain: false = all chips asleep, true = awake.
 * Called ONLY by the SCMI platform (power protocol); nothing else may
 * change LED power. Returns 0 or a negative error.
 * Implemented in bulb_mgr.c (which owns the chip list); tests provide a fake. */
int led_power_hw_set(bool on);
