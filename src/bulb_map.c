#include <errno.h>
#include "bulb_map.h"

int bulb_map(uint8_t bulb, uint8_t bulbs_per_chip, size_t num_chips,
                struct bulb_location *out){
    if(bulbs_per_chip ==0){
        return -EINVAL;
    }

    size_t chip = bulb/bulbs_per_chip;

    if(chip >= num_chips){
        return -EINVAL;
    }

    out->chip = (uint8_t)chip;
    out->local = bulb%bulbs_per_chip;
    return 0;
}