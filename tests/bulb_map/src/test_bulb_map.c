#include <zephyr/ztest.h>
#include <errno.h>
#include "bulb_map.h"

ZTEST_SUITE(bulb_map, NULL, NULL, NULL, NULL, NULL);

/* Check one mapping in a single line */
static void expect_map(uint8_t bulb, uint8_t chip, uint8_t local)
{
    struct bulb_location loc;

    zassert_equal(bulb_map(bulb, 5, 2, &loc), 0, "bulb %u rejected", bulb);
    zassert_equal(loc.chip, chip, "bulb %u: chip %u", bulb, loc.chip);
    zassert_equal(loc.local, local, "bulb %u: local %u", bulb, loc.local);
}

/* First chip: bulbs 0-4 */
ZTEST(bulb_map, test_first_chip)
{
    expect_map(0, 0, 0);
    expect_map(4, 0, 4);
}

/* Boundary: bulb 5 is the first bulb on the second chip */
ZTEST(bulb_map, test_chip_boundary)
{
    expect_map(5, 1, 0);
    expect_map(7, 1, 2);
    expect_map(9, 1, 4);
}

/* With 2 chips of 5, bulb 10 doesn't exist */
ZTEST(bulb_map, test_out_of_range)
{
    struct bulb_location loc = { .chip = 0xAA, .local = 0xAA };

    zassert_equal(bulb_map(10, 5, 2, &loc), -EINVAL, "bulb 10 accepted");
    zassert_equal(loc.chip, 0xAA, "out was written on failure");
}

/* One chip only (like a board with a single PCA9685): bulbs 5+ don't exist */
ZTEST(bulb_map, test_single_chip)
{
    struct bulb_location loc;

    zassert_equal(bulb_map(4, 5, 1, &loc), 0, "bulb 4 rejected");
    zassert_equal(bulb_map(5, 5, 1, &loc), -EINVAL, "bulb 5 accepted");
}

/* No chips at all (like qemu_riscv32): every bulb is rejected */
ZTEST(bulb_map, test_no_chips)
{
    struct bulb_location loc;

    zassert_equal(bulb_map(0, 5, 0, &loc), -EINVAL, "bulb 0 accepted");
}