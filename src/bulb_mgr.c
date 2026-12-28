/* Bulb manager: owns the command queue and each bulb's current color.
 *
 * Commands arrive on cmd_q (from protocol.c). For each one, this thread:
 *   1. if lighting a bulb whose chip is asleep, asks the SCMI platform to
 *      power that chip's domain on
 *   2. sends the color to the right PCA9685 chip (if the board has chips)
 *   3. records it in bulbs[], so GET_STATE can report it
 *   4. if every bulb on that chip is now dark, asks the platform to power
 *      that chip's domain off
 *
 * One power domain per chip: domain N = chip N in the bulb-chips list.
 * bulb_mgr is an SCMI AGENT: it decides WHEN power should change, but only
 * the platform changes it.
 */
#include <errno.h>
#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include "bulb_cmd.h"
#include "bulb_mgr.h"
#include "bulb_map.h"
#include "led_power_hw.h"
#include "pca9685_led.h"     /* PCA9685_BULBS_PER_CHIP, needed on every board */
#include "scmi_agent.h"
#include "scmi_proto.h"

LOG_MODULE_REGISTER(bulb_mgr, LOG_LEVEL_INF);

/* Queue of struct bulb_cmd, filled by protocol.c, emptied by the thread below.
 * Not static: protocol.c uses it through the extern in bulb_mgr.h. */
K_MSGQ_DEFINE(cmd_q, sizeof(struct bulb_cmd), 8, 4);

/* Each bulb's current color. Written by the bulb manager thread, read by
 * bulb_mgr_get_state() from rx_thread, so every access holds bulbs_lock. */
static struct bulb_cmd bulbs[BULB_COUNT];
K_MUTEX_DEFINE(bulbs_lock);

/* SCMI domain N must be power domain index N: the agent sends the index */
BUILD_ASSERT(SCMI_POWER_DOMAIN_CHIP0 == 0 && SCMI_POWER_DOMAIN_CHIP1 == 1,
             "SCMI domain IDs must match chip indexes");

/* ======================================================================
 * Hardware part: only compiled when the devicetree has PCA9685 chips.
 * ====================================================================== */
#ifdef CONFIG_LIGHT_HUB_PCA9685

/* The /zephyr,user node: Zephyr's place for app-specific devicetree settings */
#define ZEPHYR_USER DT_PATH(zephyr_user)

/* The board's devicetree must list the chips in order, e.g.:
 *     / { zephyr,user { bulb-chips = <&home_leds &home_leds2>; }; };
 * Position in the list = chip index = power domain. */
#if !DT_NODE_HAS_PROP(ZEPHYR_USER, bulb_chips)
#error "PCA9685 chips found, but no zephyr,user bulb-chips list in devicetree"
#endif

/* One array element per bulb-chips entry: follow the reference to its node,
 * then get that node's device */
#define CHIP_DEV(node_id, prop, idx) \
    DEVICE_DT_GET(DT_PHANDLE_BY_IDX(node_id, prop, idx)),

/* The chips, in devicetree order. Fully const, so it lives in flash. */
static const struct device *const chips[] = {
    DT_FOREACH_PROP_ELEM(ZEPHYR_USER, bulb_chips, CHIP_DEV)
};

/* One power domain per chip: SCMI must never offer a domain with no chip */
BUILD_ASSERT(ARRAY_SIZE(chips) == LED_POWER_DOMAINS,
             "bulb-chips must list exactly LED_POWER_DOMAINS chips");

/* Send one command to the right chip. Returns 0 or a negative error. */
static int apply_to_hardware(const struct bulb_cmd *cmd)
{
    struct bulb_location loc;
    int ret;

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
            LOG_ERR("Bulb chip %u (%s) not ready", (unsigned)i, chips[i]->name);
        }
    }
}

/* PLATFORM-ONLY hook (declared in led_power_hw.h): sleep or wake ONE chip.
 * Runs on the SCMI platform thread. bulb_mgr itself must never call this;
 * it asks the platform through the SCMI channel instead. */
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
    return 0;
}

static void check_chips(void)
{
    LOG_INF("No bulb chips on this board: logging only");
}

int led_power_hw_set(uint8_t domain, bool on)
{
    LOG_INF("LED power domain %u %s (no chips on this board)",
            domain, on ? "on" : "off");
    return 0;
}

#endif /* CONFIG_LIGHT_HUB_PCA9685 */

/* ======================================================================
 * Bulb -> power domain.
 * ====================================================================== */

/* Which power domain a bulb belongs to: its chip index, using the same
 * bulb_map as apply_to_hardware(), so the two can never disagree.
 * Returns 0, or -EINVAL if the bulb has no domain. */
static int bulb_domain(uint8_t bulb, uint8_t *domain)
{
    struct bulb_location loc;
    int ret = bulb_map(bulb, PCA9685_BULBS_PER_CHIP, LED_POWER_DOMAINS, &loc);

    if (ret == 0) {
        *domain = loc.chip;
    }
    return ret;
}

/* True if every bulb in this domain is dark. Caller must hold bulbs_lock. */
static bool domain_is_dark(uint8_t domain)
{
    for (uint8_t i = 0; i < BULB_COUNT; i++) {
        uint8_t d;

        if (bulb_domain(i, &d) == 0 && d == domain &&
            (bulbs[i].r != 0 || bulbs[i].g != 0 || bulbs[i].b != 0)) {
            return false;
        }
    }
    return true;
}

/* ======================================================================
 * SCMI agent: asking the platform to change a domain's power.
 * ====================================================================== */

/* What bulb_mgr last successfully asked for, per domain. Stored as "off"
 * so the all-zero default means "everything on", matching the platform
 * (the driver wakes the chips at boot). Only the bulb manager thread
 * touches it: one owner, no lock. */
static bool domain_off[LED_POWER_DOMAINS];

/* Ask the platform for one domain's power on/off, only if it needs to change.
 * Returns 0 on success, or -EIO if the request failed. */
static int request_domain_power(uint8_t domain, bool on)
{
    if (on == !domain_off[domain]) {
        return 0;                       /* already there: no round trip */
    }

    uint8_t params[12];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_POWER_STATE_SET,
        .tx = params,
        .tx_len = sizeof(params),
    };

    sys_put_le32(0, &params[0]);                               /* flags: synchronous */
    sys_put_le32(domain, &params[4]);                          /* domain_id = chip index */
    sys_put_le32(on ? SCMI_POWER_STATE_ON : SCMI_POWER_STATE_OFF, &params[8]);

    int ret = scmi_agent_send(&m);

    if (ret != 0 || m.status != SCMI_SUCCESS) {
        LOG_ERR("Domain %u power %s failed (transport %d, status %d)",
                domain, on ? "on" : "off", ret, m.status);
        return -EIO;
    }

    domain_off[domain] = !on;           /* record only what really happened */
    return 0;
}

/* ======================================================================
 * The bulb manager thread.
 * ====================================================================== */
static void bulb_mgr_thread(void *p1, void *p2, void *p3)
{
    struct bulb_cmd cmd;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    check_chips();

    /* Every bulb starts dark, so start with every domain off */
    for (uint8_t d = 0; d < LED_POWER_DOMAINS; d++) {
        request_domain_power(d, false);
    }

    while (1) {
        uint8_t domain;

        /* Sleep until protocol.c queues a command */
        k_msgq_get(&cmd_q, &cmd, K_FOREVER);

        if (bulb_domain(cmd.bulb_id, &domain) != 0) {
            LOG_WRN("Bulb %u has no power domain", cmd.bulb_id);
            continue;
        }

        bool lights_up = (cmd.r != 0 || cmd.g != 0 || cmd.b != 0);

        /* 1. Lighting a bulb: make sure ITS chip is awake first */
        if (lights_up && request_domain_power(domain, true) != 0) {
            continue;   /* can't show a color on a sleeping chip; state unchanged */
        }

        /* 2. Hardware, outside the mutex: I2C is slow */
        int ret = apply_to_hardware(&cmd);
        if (ret != 0) {
            LOG_ERR("Bulb %u update failed: %d", cmd.bulb_id, ret);
            continue;   /* bulbs[] keeps the color the bulb really shows */
        }

        /* 3. Record the color, and check whether this bulb's domain is now
         *    entirely dark, both under the lock */
        k_mutex_lock(&bulbs_lock, K_FOREVER);
        bulbs[cmd.bulb_id] = cmd;
        bool dark = domain_is_dark(domain);
        k_mutex_unlock(&bulbs_lock);

        LOG_INF("Bulb %u -> R=%u G=%u B=%u", cmd.bulb_id, cmd.r, cmd.g, cmd.b);

        /* 4. That chip has nothing lit: ask for its domain off
         *    (after unlocking: it's a full SCMI round trip) */
        if (dark) {
            request_domain_power(domain, false);
        }
    }
}

/* 1 KB stack, priority 7 (lower than rx_thread and the SCMI platform) */
K_THREAD_DEFINE(bulb_mgr_id, 1024, bulb_mgr_thread, NULL, NULL, NULL, 7, 0, 0);

/* Copy one bulb's current color into *out. Called by protocol.c for GET_STATE.
 * Returns 0, or -EINVAL if the id is out of range. */
int bulb_mgr_get_state(uint8_t id, struct bulb_cmd *out)
{
    if (id >= BULB_COUNT) {
        return -EINVAL;
    }

    k_mutex_lock(&bulbs_lock, K_FOREVER);
    *out = bulbs[id];
    k_mutex_unlock(&bulbs_lock);

    out->bulb_id = id;
    return 0;
}