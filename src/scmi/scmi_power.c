#include <stdbool.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include "scmi_power.h"
#include "scmi_proto.h"
#include "led_power_hw.h"

LOG_MODULE_REGISTER(scmi_power, LOG_LEVEL_INF);

/* Current state of the LED power domain. The driver wakes the chips at boot,
 * so it starts ON. Only the platform thread touches this: one owner, no lock. */
static bool leds_powered = true;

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
    if (domain != SCMI_POWER_DOMAIN_LEDS) {
        return SCMI_NOT_FOUND;              /* no such power domain */
    }
    if (state != SCMI_POWER_STATE_ON && state != SCMI_POWER_STATE_OFF) {
        return SCMI_INVALID_PARAMETERS;     /* only ON and OFF exist here */
    }

    bool want_on = (state == SCMI_POWER_STATE_ON);

    if (want_on == leds_powered) {
        return SCMI_SUCCESS;                /* already there: no hardware access */
    }

    if (led_power_hw_set(want_on) != 0) {
        LOG_ERR("LED power %s failed", want_on ? "on" : "off");
        return SCMI_HARDWARE_ERROR;         /* state unchanged */
    }

    leds_powered = want_on;
    LOG_INF("LED power domain %s", want_on ? "ON" : "OFF");
    return SCMI_SUCCESS;
}

/* POWER_STATE_GET: params = domain_id; result = power_state */
static int32_t power_state_get(const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t *resp_len)
{
    if (req_len != sizeof(uint32_t)) {
        return SCMI_INVALID_PARAMETERS;
    }
    if (sys_get_le32(req) != SCMI_POWER_DOMAIN_LEDS) {
        return SCMI_NOT_FOUND;
    }

    sys_put_le32(leds_powered ? SCMI_POWER_STATE_ON : SCMI_POWER_STATE_OFF, resp);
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

    case SCMI_MSG_POWER_STATE_SET:
        return power_state_set(req, req_len);

    case SCMI_MSG_POWER_STATE_GET:
        return power_state_get(req, req_len, resp, resp_len);

    default:
        return SCMI_NOT_SUPPORTED;
    }
}
