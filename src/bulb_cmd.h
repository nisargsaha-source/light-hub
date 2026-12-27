#pragma once

#include <stdint.h>

#define BULB_COUNT 8

/* One "set this bulb to this colour" request */
struct bulb_cmd {
    uint8_t bulb_id;
    uint8_t r;
    uint8_t g;
    uint8_t b;
};
