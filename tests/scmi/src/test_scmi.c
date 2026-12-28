#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <errno.h>
#include "scmi_agent.h"
#include "scmi_base.h"
#include "scmi_channel.h"
#include "scmi_proto.h"
#include "scmi_power.h"
#include "led_power_hw.h"

ZTEST_SUITE(scmi, NULL, NULL, NULL, NULL, NULL);

/* ---- Header encoding: B1's worked examples, checked by code ---- */

ZTEST(scmi, test_header_encode)
{
    /* protocol 0x11, message 0x04, token 5:
     * 0x04 | (0x11 << 10) | (5 << 18) = 0x04 | 0x4400 | 0x140000 = 0x00144404 */
    zassert_equal(scmi_hdr_make(0x11, 0x04, 5), 0x00144404, "encode");
}

ZTEST(scmi, test_header_decode)
{
    /* 0x00084010: message 0x10, protocol 0x10, token 2 */
    uint32_t hdr = 0x00084010;

    zassert_equal(scmi_hdr_msg_id(hdr), 0x10, "msg id");
    zassert_equal(scmi_hdr_protocol(hdr), 0x10, "protocol");
    zassert_equal(scmi_hdr_token(hdr), 2, "token");
}

/* ---- Full exchanges through the channel ---- */

/* Ask for the Base version, in either completion or polling mode */
static void check_version(bool poll)
{
    uint8_t buf[4];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_BASE,
        .message_id = SCMI_MSG_PROTOCOL_VERSION,
        .rx = buf,
        .rx_size = sizeof(buf),
        .poll = poll,
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_SUCCESS, "status %d", m.status);
    zassert_equal(m.rx_len, 4, "rx_len %u", (unsigned)m.rx_len);
    zassert_equal(sys_get_le32(buf), SCMI_BASE_VERSION, "version");
}

ZTEST(scmi, test_version_completion)
{
    check_version(false);
}

ZTEST(scmi, test_version_polling)
{
    check_version(true);
}

/* After any reply, the channel is free again for the next request */
ZTEST(scmi, test_channel_free_after_reply)
{
    check_version(false);
    zassert_true(scmi_shmem.channel_status & SCMI_CHAN_FREE, "channel left busy");
}

/* Protocol nobody implements: NOT_SUPPORTED, no results */
ZTEST(scmi, test_unknown_protocol)
{
    struct scmi_msg m = { .protocol_id = 0x7E, .message_id = 0 };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_NOT_SUPPORTED, "status %d", m.status);
    zassert_equal(m.rx_len, 0, "unexpected results");
}

/* Known protocol, unknown message: NOT_SUPPORTED */
ZTEST(scmi, test_unknown_message)
{
    struct scmi_msg m = { .protocol_id = SCMI_PROTOCOL_BASE, .message_id = 0x7F };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_NOT_SUPPORTED, "status %d", m.status);
}

/* PROTOCOL_VERSION takes no parameters: sending one is INVALID_PARAMETERS */
ZTEST(scmi, test_version_with_parameters)
{
    const uint8_t extra[4] = { 1, 2, 3, 4 };
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_BASE,
        .message_id = SCMI_MSG_PROTOCOL_VERSION,
        .tx = extra,
        .tx_len = sizeof(extra),
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_INVALID_PARAMETERS, "status %d", m.status);
}

/* Request larger than shared memory: rejected before touching the channel */
ZTEST(scmi, test_request_too_big)
{
    uint8_t big[SCMI_MAX_PAYLOAD + 1] = { 0 };
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_BASE,
        .tx = big,
        .tx_len = sizeof(big),
    };

    zassert_equal(scmi_agent_send(&m), -EMSGSIZE, "oversized request accepted");
}

/* Reply bigger than the caller's buffer: -EMSGSIZE, no overflow */
ZTEST(scmi, test_reply_too_big_for_buffer)
{
    uint8_t small[2];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_BASE,
        .message_id = SCMI_MSG_PROTOCOL_VERSION,
        .rx = small,
        .rx_size = sizeof(small),
    };

    zassert_equal(scmi_agent_send(&m), -EMSGSIZE, "overflowed caller's buffer");
}

/* ================= Power domain protocol ================= */

/* Fake hardware backend: records calls, can pretend to fail */
static int fake_calls;
static bool fake_last_on;
static int fake_return;

int led_power_hw_set(bool on)
{
    fake_calls++;
    fake_last_on = on;
    return fake_return;
}

/* Send POWER_STATE_SET; returns the SCMI status */
static int32_t power_set(uint32_t flags, uint32_t domain, uint32_t state)
{
    uint8_t params[12];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_POWER_STATE_SET,
        .tx = params,
        .tx_len = sizeof(params),
    };

    sys_put_le32(flags, &params[0]);
    sys_put_le32(domain, &params[4]);
    sys_put_le32(state, &params[8]);

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    return m.status;
}

/* Send POWER_STATE_GET for the LED domain; returns the reported state */
static uint32_t power_get(void)
{
    uint8_t params[4];
    uint8_t buf[4];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_POWER_STATE_GET,
        .tx = params,
        .tx_len = sizeof(params),
        .rx = buf,
        .rx_size = sizeof(buf),
    };

    sys_put_le32(SCMI_POWER_DOMAIN_LEDS, params);
    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_SUCCESS, "get status %d", m.status);
    zassert_equal(m.rx_len, 4, "rx_len %u", (unsigned)m.rx_len);
    return sys_get_le32(buf);
}

/* Before each power test: domain back ON, fake reset */
static void power_reset(void *fixture)
{
    ARG_UNUSED(fixture);
    fake_return = 0;
    power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_ON);
    fake_calls = 0;
}

ZTEST_SUITE(scmi_power, NULL, NULL, power_reset, NULL, NULL);

ZTEST(scmi_power, test_version)
{
    uint8_t buf[4];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_PROTOCOL_VERSION,
        .rx = buf,
        .rx_size = sizeof(buf),
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_SUCCESS, "status %d", m.status);
    zassert_equal(sys_get_le32(buf), SCMI_POWER_VERSION, "version");
}

/* OFF: hardware called with false, GET reports OFF */
ZTEST(scmi_power, test_off)
{
    zassert_equal(power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_OFF),
                  SCMI_SUCCESS, "set off");
    zassert_equal(fake_calls, 1, "hardware calls %d", fake_calls);
    zassert_false(fake_last_on, "hardware told on");
    zassert_equal(power_get(), SCMI_POWER_STATE_OFF, "state not off");
}

/* OFF then ON: hardware called with true, GET reports ON */
ZTEST(scmi_power, test_off_then_on)
{
    power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_OFF);
    zassert_equal(power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_ON),
                  SCMI_SUCCESS, "set on");
    zassert_equal(fake_calls, 2, "hardware calls %d", fake_calls);
    zassert_true(fake_last_on, "hardware told off");
    zassert_equal(power_get(), SCMI_POWER_STATE_ON, "state not on");
}

/* Already ON: success, but no hardware access (idempotent) */
ZTEST(scmi_power, test_same_state_skips_hardware)
{
    zassert_equal(power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_ON),
                  SCMI_SUCCESS, "set on");
    zassert_equal(fake_calls, 0, "hardware touched %d times", fake_calls);
}

/* Hardware fails: HARDWARE_ERROR, and the state does NOT change */
ZTEST(scmi_power, test_hardware_failure)
{
    fake_return = -EIO;

    zassert_equal(power_set(0, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_OFF),
                  SCMI_HARDWARE_ERROR, "failure not reported");
    zassert_equal(power_get(), SCMI_POWER_STATE_ON, "state changed despite failure");
}

/* Invalid requests are rejected without touching hardware */
ZTEST(scmi_power, test_unknown_domain)
{
    zassert_equal(power_set(0, 1, SCMI_POWER_STATE_OFF), SCMI_NOT_FOUND, "domain 1");
    zassert_equal(fake_calls, 0, "hardware touched");
}

ZTEST(scmi_power, test_invalid_state)
{
    zassert_equal(power_set(0, SCMI_POWER_DOMAIN_LEDS, 0x12345678),
                  SCMI_INVALID_PARAMETERS, "bad state accepted");
    zassert_equal(fake_calls, 0, "hardware touched");
}

ZTEST(scmi_power, test_async_flag_not_supported)
{
    zassert_equal(power_set(1, SCMI_POWER_DOMAIN_LEDS, SCMI_POWER_STATE_OFF),
                  SCMI_NOT_SUPPORTED, "async accepted");
    zassert_equal(fake_calls, 0, "hardware touched");
}
