#include <stdbool.h>
#include <string.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include "scmi_power.h"
#include "scmi_proto.h"
#include "led_power_hw.h"

LOG_MODULE_REGISTER(scmi_power, LOG_LEVEL_INF);

/* Each domain's current state, indexed by domain ID. Stored as "off" so the
 * zero-initialized array means "all ON", which matches boot: the driver wakes
 * every chip. Only the platform thread touches this: one owner, no lock. */
static bool domain_off[LED_POWER_DOMAINS];

/* Each domain's name, reported by POWER_DOMAIN_ATTRIBUTES. Index = domain ID. */
static const char *const domain_names[] = {
    "led_chip0",    /* bulbs 0-4 */
    "led_chip1",    /* bulbs 5-9 */
};

BUILD_ASSERT(ARRAY_SIZE(domain_names) == LED_POWER_DOMAINS,
             "one name per LED power domain");

/* PROTOCOL_ATTRIBUTES: no params; result = attributes, statistics address
 * (low, high) and statistics length. attributes bits 15:0 = domain count.
 * No statistics region here, so those three words are 0. */
static int32_t protocol_attributes(size_t req_len, uint8_t *resp, size_t *resp_len)
{
    if (req_len != 0) {
        return SCMI_INVALID_PARAMETERS;
    }

    sys_put_le32(LED_POWER_DOMAINS & 0xFFFF, &resp[0]);
    sys_put_le32(0, &resp[4]);      /* statistics address, low 32 bits */
    sys_put_le32(0, &resp[8]);      /* statistics address, high 32 bits */
    sys_put_le32(0, &resp[12]);     /* statistics length */
    *resp_len = 4 * sizeof(uint32_t);
    return SCMI_SUCCESS;
}

/* POWER_DOMAIN_ATTRIBUTES: params = domain_id; result = attributes, name[16] */
static int32_t domain_attributes(const uint8_t *req, size_t req_len,
                                 uint8_t *resp, size_t *resp_len)
{
    if (req_len != sizeof(uint32_t)) {
        return SCMI_INVALID_PARAMETERS;
    }

    uint32_t domain = sys_get_le32(req);

    if (domain >= LED_POWER_DOMAINS) {
        return SCMI_NOT_FOUND;
    }

    /* Only synchronous POWER_STATE_SET, no notifications */
    sys_put_le32(SCMI_POWER_ATTR_SYNC, &resp[0]);

    /* Name field is always 16 bytes: zero it, then copy at most 15 chars
     * so there's always a terminating NUL */
    uint8_t *name = &resp[sizeof(uint32_t)];

    memset(name, 0, SCMI_POWER_NAME_LEN);
    strncpy((char *)name, domain_names[domain], SCMI_POWER_NAME_LEN - 1);

    *resp_len = sizeof(uint32_t) + SCMI_POWER_NAME_LEN;
    return SCMI_SUCCESS;
}

/* POWER_STATE_SET: params = flags, domain_id, power_state (3 x uint32) */
static int32_t power_state_set(const uint8_t *req, size_t req_len)
{
    if (req_len != 3 * sizeof(uint32_t)) {
        return SCMI_INVALID_PARAMETERS;
    }

    uint32_t flags  = sys_get_le32(&req[0]);
    uint32_t domain = sys_get_le32(&req[4]);
    uint32_t state  = sys_get_le32(&req[8]);

    if (flags != 0) {
        return SCMI_NOT_SUPPORTED;          /* async replies not implemented */
    }
    if (domain >= LED_POWER_DOMAINS) {
        return SCMI_NOT_FOUND;              /* no such power domain */
    }
    if (state != SCMI_POWER_STATE_ON && state != SCMI_POWER_STATE_OFF) {
        return SCMI_INVALID_PARAMETERS;     /* only ON and OFF exist here */
    }

    bool want_on = (state == SCMI_POWER_STATE_ON);

    if (want_on == !domain_off[domain]) {
        return SCMI_SUCCESS;                /* already there: no hardware access */
    }

    if (led_power_hw_set(domain, want_on) != 0) {
        LOG_ERR("LED power domain %u %s failed", domain, want_on ? "on" : "off");
        return SCMI_HARDWARE_ERROR;         /* state unchanged */
    }

    domain_off[domain] = !want_on;
    LOG_INF("LED power domain %u %s", domain, want_on ? "ON" : "OFF");
    return SCMI_SUCCESS;
}

/* POWER_STATE_GET: params = domain_id; result = power_state */
static int32_t power_state_get(const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t *resp_len)
{
    if (req_len != sizeof(uint32_t)) {
        return SCMI_INVALID_PARAMETERS;
    }

    uint32_t domain = sys_get_le32(req);

    if (domain >= LED_POWER_DOMAINS) {
        return SCMI_NOT_FOUND;
    }

    sys_put_le32(domain_off[domain] ? SCMI_POWER_STATE_OFF : SCMI_POWER_STATE_ON, resp);
    *resp_len = sizeof(uint32_t);
    return SCMI_SUCCESS;
}

int32_t scmi_power_handle(uint8_t msg_id, const uint8_t *req, size_t req_len,
                          uint8_t *resp, size_t *resp_len)
{
    switch (msg_id) {
    case SCMI_MSG_PROTOCOL_VERSION:
        if (req_len != 0) {
            return SCMI_INVALID_PARAMETERS;
        }
        sys_put_le32(SCMI_POWER_VERSION, resp);
        *resp_len = sizeof(uint32_t);
        return SCMI_SUCCESS;

    case SCMI_MSG_PROTOCOL_ATTRIBUTES:
        return protocol_attributes(req_len, resp, resp_len);

    case SCMI_MSG_POWER_DOMAIN_ATTRIBUTES:
        return domain_attributes(req, req_len, resp, resp_len);

    case SCMI_MSG_POWER_STATE_SET:
        return power_state_set(req, req_len);

    case SCMI_MSG_POWER_STATE_GET:
        return power_state_get(req, req_len, resp, resp_len);

    default:
        return SCMI_NOT_SUPPORTED;
    }
}
