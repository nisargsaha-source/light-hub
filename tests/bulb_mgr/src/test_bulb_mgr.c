/* Integration test: a command put on cmd_q must reach the right
 * registers on the right emulated chip, and GET_STATE must report it. */
#include <zephyr/ztest.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/emul.h>
#include "bulb_cmd.h"
#include "bulb_mgr.h"
#include "pca9685_emul.h"

/* The two emulated chips, found by their devicetree labels */
static const struct emul *chip_a = EMUL_DT_GET(DT_NODELABEL(home_leds));    /* 0x40 */
static const struct emul *chip_b = EMUL_DT_GET(DT_NODELABEL(home_leds2));   /* 0x41 */

/* One output's 4 registers (ON_L, ON_H, OFF_L, OFF_H), from the datasheet */
#define FULL_ON   0x00, 0x10, 0x00, 0x00
#define FULL_OFF  0x00, 0x00, 0x00, 0x10

/* Compare one bulb's 12 registers on one chip. local = bulb number on that chip. */
static void check_bulb(const struct emul *target, uint8_t local, const uint8_t expected[12])
{
    uint8_t actual[12];
    uint8_t start = 0x06 + 12 * local;

    for (int i = 0; i < 12; i++) {
        actual[i] = pca9685_emul_get_reg(target, start + i);
    }
    zassert_mem_equal(actual, expected, 12, "local bulb %u registers differ", local);
}

/* Queue a command the same way protocol.c does, then give the lower-priority
 * bulb manager thread time to apply it. native_sim time is simulated, so
 * this is deterministic, not a race. */
static void send_cmd(uint8_t id, uint8_t r, uint8_t g, uint8_t b)
{
    struct bulb_cmd cmd = { .bulb_id = id, .r = r, .g = g, .b = b };

    zassert_equal(k_msgq_put(&cmd_q, &cmd, K_NO_WAIT), 0, "queue full");
    k_msleep(50);
}

ZTEST_SUITE(bulb_mgr, NULL, NULL, NULL, NULL, NULL);

/* Global bulb 2 -> chip A (first in bulb-chips), local bulb 2 */
ZTEST(bulb_mgr, test_first_chip)
{
    const uint8_t red[12] = { FULL_ON, FULL_OFF, FULL_OFF };

    send_cmd(2, 255, 0, 0);
    check_bulb(chip_a, 2, red);
}

/* Global bulb 6 -> chip B (second in bulb-chips), local bulb 1.
 * Only passes if the devicetree order, bulb_map, and the driver all agree. */
ZTEST(bulb_mgr, test_second_chip)
{
    const uint8_t blue[12] = { FULL_OFF, FULL_OFF, FULL_ON };

    send_cmd(6, 0, 0, 255);
    check_bulb(chip_b, 1, blue);
}

/* GET_STATE reports what was actually applied */
ZTEST(bulb_mgr, test_state_after_apply)
{
    struct bulb_cmd state;

    send_cmd(5, 10, 20, 30);

    zassert_equal(bulb_mgr_get_state(5, &state), 0, "get_state failed");
    zassert_equal(state.bulb_id, 5, "bulb_id");
    zassert_equal(state.r, 10, "r");
    zassert_equal(state.g, 20, "g");
    zassert_equal(state.b, 30, "b");
}