#pragma once

#include <stddef.h>
#include <stdint.h>

/*where a global bulb number lives: which chip, and which bulb on which chip*/
struct bulb_location {
    uint8_t chip;
    uint8_t local;
};


/* Map a global bulb number to a chip and local bulb.
 * Returns 0, or -EINVAL if the bulb doesn't exist with this many chips.
 * Only writes *out on success. */
int bulb_map(uint8_t bulb, uint8_t bulbs_per_chip, size_t num_chips,
             struct bulb_location *out);