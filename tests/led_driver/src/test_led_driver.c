#include <zephyr/ztest.h>
#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <errno.h>
#include "pca9685_emul.h"
#include "pca9685_led.h"

/* The real driver and the emulated chip, both on the same devicetree node */
static const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(home_leds));
static const struct emul *chip = EMUL_DT_GET(DT_NODELABEL(home_leds));

static const struct device *dev2 = DEVICE_DT_GET(DT_NODELABEL(home_leds2));
static const struct emul *chip2 = EMUL_DT_GET(DT_NODELABEL(home_leds2));

/* Register patterns for one output (ON_L, ON_H, OFF_L, OFF_H),
 * worked out by hand from the datasheet rules, not from the driver code */
#define FULL_ON   0x00, 0x10, 0x00, 0x00
#define FULL_OFF  0x00, 0x00, 0x00, 0x10

/* Read a bulb's 12 registers out of the emulated chip and compare */
static void check_bulb(const struct emul *target, uint8_t bulb, const uint8_t expected[12])
{
    uint8_t actual[12];
    uint8_t start = 0x06 + 12 * bulb;

    for (int i = 0; i < 12; i++) {
        actual[i] = pca9685_emul_get_reg(target, start + i);
    }
    zassert_mem_equal(actual, expected, 12, "bulb %u registers differ", bulb);
}
ZTEST_SUITE(led_driver, NULL, NULL, NULL, NULL, NULL);

/* Init ran at boot: device ready, chip awake with auto-increment on */
ZTEST(led_driver, test_init_wakes_chip)
{
    zassert_true(device_is_ready(dev), "device not ready");
    zassert_equal(pca9685_emul_get_reg(chip, 0x00), 0x20,
                  "MODE1 = 0x%02x", pca9685_emul_get_reg(chip, 0x00));
}

/* 255 and 0 use the full-on / full-off flags */
ZTEST(led_driver, test_full_red)
{
    const uint8_t expected[12] = { FULL_ON, FULL_OFF, FULL_OFF };

    zassert_equal(pca9685_set_rgb(dev, 2, 255, 0, 0), 0, "set_rgb failed");
    check_bulb(chip, 2, expected);
}

/* 128 -> 128 * 4095 / 255 = 2055 = 0x807 -> OFF_L 0x07, OFF_H 0x08 */
ZTEST(led_driver, test_half_red)
{
    const uint8_t expected[12] = { 0x00, 0x00, 0x07, 0x08, FULL_OFF, FULL_OFF };

    zassert_equal(pca9685_set_rgb(dev, 2, 128, 0, 0), 0, "set_rgb failed");
    check_bulb(chip, 2, expected);
}

/* Smallest non-zero value: 1 -> 4095 / 255 = 16 = 0x010 -> OFF_L 0x10, OFF_H 0x00 */
ZTEST(led_driver, test_lowest_value)
{
    const uint8_t expected[12] = { FULL_OFF, FULL_OFF, 0x00, 0x00, 0x10, 0x00 };

    zassert_equal(pca9685_set_rgb(dev, 3, 0, 0, 1), 0, "set_rgb failed");
    check_bulb(chip, 3, expected);
}

/* Bulb 5 doesn't exist on one chip */
ZTEST(led_driver, test_invalid_bulb)
{
    zassert_equal(pca9685_set_rgb(dev, PCA9685_BULBS_PER_CHIP, 0, 0, 0), -EINVAL,
                  "bulb %d was accepted", PCA9685_BULBS_PER_CHIP);
}

/* Neighbouring bulbs must not overwrite each other */
ZTEST(led_driver, test_bulbs_dont_overlap)
{
    const uint8_t white[12] = { FULL_ON, FULL_ON, FULL_ON };
    const uint8_t off[12]   = { FULL_OFF, FULL_OFF, FULL_OFF };

    zassert_equal(pca9685_set_rgb(dev, 0, 255, 255, 255), 0, "set_rgb 0 failed");
    zassert_equal(pca9685_set_rgb(dev, 1, 0, 0, 0), 0, "set_rgb 1 failed");

    check_bulb(chip, 0, white);
    check_bulb(chip, 1, off);
}

/* The last bulb uses outputs 12-14; output 15 (registers 0x42-0x45) must stay untouched */
ZTEST(led_driver, test_last_bulb_boundary)
{
    const uint8_t expected[12] = { FULL_ON, FULL_ON, FULL_ON };

    zassert_equal(pca9685_set_rgb(dev, 4, 255, 255, 255), 0, "set_rgb 4 failed");
    check_bulb(chip, 4, expected);

    for (uint8_t reg = 0x42; reg <= 0x45; reg++) {
        zassert_equal(pca9685_emul_get_reg(chip, reg), 0,
                      "output 15 register 0x%02x was written", reg);
    }
}

/* Second chip came up at boot too */
ZTEST(led_driver, test_second_chip_init)
{
    zassert_true(device_is_ready(dev2), "second chip not ready");
    zassert_equal(pca9685_emul_get_reg(chip2, 0x00), 0x20,
                  "chip 2 MODE1 = 0x%02x", pca9685_emul_get_reg(chip2, 0x00));
}

/* Writing one chip never changes the other */
ZTEST(led_driver, test_chips_independent)
{
    const uint8_t white[12] = { FULL_ON, FULL_ON, FULL_ON };
    const uint8_t red[12]   = { FULL_ON, FULL_OFF, FULL_OFF };

    zassert_equal(pca9685_set_rgb(dev, 0, 255, 255, 255), 0, "chip 1 write failed");
    zassert_equal(pca9685_set_rgb(dev2, 0, 255, 0, 0), 0, "chip 2 write failed");

    /* Same bulb number on both chips, different colors */
    check_bulb(chip, 0, white);
    check_bulb(chip2, 0, red);
}

/* Sleep sets the SLEEP bit (keeping auto-increment); waking clears it,
 * and the emulated chip clears RESTART by itself, back to plain 0x20 */
ZTEST(led_driver, test_power_off_and_on)
{
    zassert_equal(pca9685_set_power(dev, false), 0, "sleep failed");
    zassert_equal(pca9685_emul_get_reg(chip, 0x00), 0x30,
                  "asleep: MODE1 = 0x%02x", pca9685_emul_get_reg(chip, 0x00));

    zassert_equal(pca9685_set_power(dev, true), 0, "wake failed");
    zassert_equal(pca9685_emul_get_reg(chip, 0x00), 0x20,
                  "awake: MODE1 = 0x%02x", pca9685_emul_get_reg(chip, 0x00));
}