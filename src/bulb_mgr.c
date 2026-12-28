/* Bulb manager: owns the command queue and each bulb's current color.
 *
 * Commands arrive on cmd_q (from protocol.c). For each one, this thread:
 *   1. sends the color to the right PCA9685 chip (if the board has chips)
 *   2. records it in bulbs[], so GET_STATE can report it
 *
 * On boards with no chips (qemu_riscv32) it only logs, so the same file
 * builds for every board. Devicetree decides which version is compiled.
 */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include "bulb_cmd.h"
#include "bulb_mgr.h"
#include "bulb_map.h"
#include "led_power_hw.h"

LOG_MODULE_REGISTER(bulb_mgr, LOG_LEVEL_INF);

/* Queue of struct bulb_cmd, filled by protocol.c, emptied by the thread below.
 * Not static: protocol.c uses it through the extern in bulb_mgr.h. */
K_MSGQ_DEFINE(cmd_q, sizeof(struct bulb_cmd), 8, 4);

/* Each bulb's current color. Written by the bulb manager thread, read by
 * bulb_mgr_get_state() from rx_thread, so every access holds bulbs_lock. */
static struct bulb_cmd bulbs[BULB_COUNT];
K_MUTEX_DEFINE(bulbs_lock);

/* ======================================================================
 * Hardware part: only compiled when the devicetree has PCA9685 chips.
 *
 * CONFIG_LIGHT_HUB_PCA9685 comes from the project's Kconfig file. It turns
 * on by itself when the devicetree contains a "lighthub,pca9685-led" node
 * (through DT_HAS_LIGHTHUB_PCA9685_LED_ENABLED), and stays off otherwise.
 * ====================================================================== */
#ifdef CONFIG_LIGHT_HUB_PCA9685

#include "pca9685_led.h"

/* The /zephyr,user node: Zephyr's place for app-specific devicetree settings.
 * DT_PATH finds a node by its path from the root. In C macro names, ',' and
 * '-' become '_', so "zephyr,user" is written zephyr_user. The result is a
 * node identifier: a token other DT_ macros accept to mean "this node". */
#define ZEPHYR_USER DT_PATH(zephyr_user)

/* The board's devicetree must list the chips in order, e.g.:
 *
 *     / {
 *         zephyr,user {
 *             bulb-chips = <&home_leds &home_leds2>;
 *         };
 *     };
 *
 * Each &label is a phandle: a reference to another node. Position in the
 * list = chip index: chip 0 drives bulbs 0-4, chip 1 drives bulbs 5-9.
 * Instance numbers can't be used for this, because Zephyr doesn't guarantee
 * which node gets which instance number.
 *
 * If a board has chips but no list, stop the build with a clear message
 * instead of silently building firmware whose bulbs never light. */
#if !DT_NODE_HAS_PROP(ZEPHYR_USER, bulb_chips)
#error "PCA9685 chips found, but no zephyr,user bulb-chips list in devicetree"
#endif

/* Helper that produces ONE array element. DT_FOREACH_PROP_ELEM (below)
 * calls it once per entry of the bulb-chips list, passing:
 *   node_id = the node holding the property (zephyr,user)
 *   prop    = the property name (bulb_chips)
 *   idx     = which entry: 0, 1, ...
 *
 * From the inside out:
 *   DT_PHANDLE_BY_IDX(node_id, prop, idx)
 *       follows entry idx to the node it references (like dereferencing
 *       a pointer): entry 0 -> led-controller@40, entry 1 -> led-controller@41
 *   DEVICE_DT_GET(...)
 *       turns that node into its device: the struct device that the driver's
 *       DEVICE_DT_INST_DEFINE created for it
 *   trailing comma
 *       separates the elements inside the array's { } */
#define CHIP_DEV(node_id, prop, idx) \
    DEVICE_DT_GET(DT_PHANDLE_BY_IDX(node_id, prop, idx)),

/* The chips, in the order listed in devicetree.
 *
 * Reading the declaration right to left:
 *   chips[]              an array, sized by its initializer
 *   *const               each element is a pointer that can't be repointed
 *   const struct device  pointing to a device that can't be modified
 *   static               private to this file
 * Fully const, so on a real MCU the whole table lives in flash, not RAM.
 *
 * DT_FOREACH_PROP_ELEM(node, prop, macro) pastes macro(node, prop, idx)
 * once per element of the property, in order. How it expands:
 *
 *   1. FOREACH pastes the helper once per entry:
 *          CHIP_DEV(ZEPHYR_USER, bulb_chips, 0)
 *          CHIP_DEV(ZEPHYR_USER, bulb_chips, 1)
 *
 *   2. each CHIP_DEV becomes DEVICE_DT_GET(...), with its comma:
 *          DEVICE_DT_GET(<entry 0 of bulb-chips>),
 *          DEVICE_DT_GET(<entry 1 of bulb-chips>),
 *
 *   3. the references are followed to the actual nodes:
 *          DEVICE_DT_GET(<node led-controller@40>),
 *          DEVICE_DT_GET(<node led-controller@41>),
 *
 *   4. which become the addresses of the devices the driver created:
 *          &__device_dts_ord_37,    (chip at 0x40)
 *          &__device_dts_ord_38,    (chip at 0x41)
 *      (ordinal numbers vary from build to build)
 *
 * All of this happens at compile time: at runtime chips[] is just two
 * fixed addresses, with no devicetree work. */
static const struct device *const chips[] = {
    DT_FOREACH_PROP_ELEM(ZEPHYR_USER, bulb_chips, CHIP_DEV)
};

/* Send one command to the right chip. Returns 0 or a negative error.
 *
 * Path for "bulb 6 -> blue", with two chips:
 *   bulb_map: 6 / 5 = chip 1, 6 % 5 = local bulb 1
 *   chips[1]  = device for led-controller@41
 *   pca9685_set_rgb(chips[1], 1, ...) -> I2C write to 0x41, registers 0x12-0x1D */
static int apply_to_hardware(const struct bulb_cmd *cmd)
{
    struct bulb_location loc;
    int ret;

    /* ARRAY_SIZE(chips) = number of chips in the devicetree list (2 here).
     * Add a chip to the list and this grows automatically. */
    ret = bulb_map(cmd->bulb_id, PCA9685_BULBS_PER_CHIP, ARRAY_SIZE(chips), &loc);
    if (ret != 0) {
        LOG_WRN("Bulb %u has no chip on this board", cmd->bulb_id);
        return ret;
    }

    return pca9685_set_rgb(chips[loc.chip], loc.local, cmd->r, cmd->g, cmd->b);
}

/* At startup, report any chip whose driver init failed */
static void check_chips(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(chips); i++) {
        if (!device_is_ready(chips[i])) {
            /* ->name is the devicetree node name, e.g. "led-controller@40" */
            LOG_ERR("Bulb chip %u (%s) not ready", (unsigned)i, chips[i]->name);
        }
    }
}

/* One power domain per chip: if the devicetree list and LED_POWER_DOMAINS
 * disagree, SCMI would offer domains that don't exist (or hide real ones). */
BUILD_ASSERT(ARRAY_SIZE(chips) == LED_POWER_DOMAINS,
             "bulb-chips length must equal LED_POWER_DOMAINS in led_power_hw.h");

/* Platform-only hook: sleep or wake one chip. Domain N = chips[N]. */
int led_power_hw_set(uint8_t domain, bool on)
{
    if (domain >= ARRAY_SIZE(chips)) {
        return -EINVAL;
    }
    return pca9685_set_power(chips[domain], on);
}

#else  /* No chips on this board (qemu_riscv32): logging only */

static int apply_to_hardware(const struct bulb_cmd *cmd)
{
    ARG_UNUSED(cmd);
    return 0;   /* nothing to drive, so "success" */
}

static void check_chips(void)
{
    LOG_INF("No bulb chips on this board: logging only");
}

int led_power_hw_set(uint8_t domain, bool on)
{
    if (domain >= LED_POWER_DOMAINS) {
        return -EINVAL;
    }
    LOG_INF("LED power domain %u %s (no chips on this board)",
            domain, on ? "on" : "off");
    return 0;
}

#endif /* CONFIG_LIGHT_HUB_PCA9685 */

/* ======================================================================
 * The bulb manager thread. The same on every board: the #ifdef above
 * picks which apply_to_hardware() and check_chips() it calls.
 * ====================================================================== */
static void bulb_mgr_thread(void *p1, void *p2, void *p3)
{
    struct bulb_cmd cmd;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    check_chips();

    while (1) {
        /* Sleep until protocol.c queues a command */
        k_msgq_get(&cmd_q, &cmd, K_FOREVER);

        /* Hardware first, and outside the mutex: I2C is slow, and
         * GET_STATE (in rx_thread) should never wait on it. */
        int ret = apply_to_hardware(&cmd);
        if (ret != 0) {
            LOG_ERR("Bulb %u update failed: %d", cmd.bulb_id, ret);
            /* Skip the state update, so bulbs[] keeps the color the
             * bulb is really showing. GET_STATE stays truthful. */
            continue;
        }

        /* Only touch shared data while holding the lock, and keep it short */
        k_mutex_lock(&bulbs_lock, K_FOREVER);
        bulbs[cmd.bulb_id] = cmd;
        k_mutex_unlock(&bulbs_lock);

        /* Log after unlocking: logging is slow too */
        LOG_INF("Bulb %u -> R=%u G=%u B=%u", cmd.bulb_id, cmd.r, cmd.g, cmd.b);
    }
}

/* 1 KB stack, priority 7 (lower than rx_thread, so receiving is never starved) */
K_THREAD_DEFINE(bulb_mgr_id, 1024, bulb_mgr_thread, NULL, NULL, NULL, 7, 0, 0);

/* Copy one bulb's current color into *out. Called by protocol.c for GET_STATE.
 * Returns 0, or -EINVAL if the id is out of range. */
int bulb_mgr_get_state(uint8_t id, struct bulb_cmd *out)
{
    /* Check before locking: never return while holding a mutex */
    if (id >= BULB_COUNT) {
        return -EINVAL;
    }

    k_mutex_lock(&bulbs_lock, K_FOREVER);
    *out = bulbs[id];               /* copy the struct while holding the lock */
    k_mutex_unlock(&bulbs_lock);

    out->bulb_id = id;              /* correct even for a bulb never set */
    return 0;
}