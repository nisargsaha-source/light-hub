#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <errno.h>
#include <string.h>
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

#define CHIP0 SCMI_POWER_DOMAIN_CHIP0
#define CHIP1 SCMI_POWER_DOMAIN_CHIP1

/* Fake hardware backend: records calls, can pretend to fail */
static int fake_calls;
static uint8_t fake_last_domain;
static bool fake_last_on;
static int fake_return;
static uint32_t fake_chan_status;   /* channel_status seen DURING a request */

int led_power_hw_set(uint8_t domain, bool on)
{
    /* This runs on the platform thread, in the middle of handling a
     * request: the moment the channel must still read "busy" */
    fake_chan_status = scmi_shmem.channel_status;
    fake_calls++;
    fake_last_domain = domain;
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

/* Send POWER_STATE_GET for one domain; m is filled in for the caller to check */
static void power_get_msg(uint32_t domain, struct scmi_msg *m, uint8_t buf[4])
{
    uint8_t params[4];

    sys_put_le32(domain, params);
    *m = (struct scmi_msg){
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_POWER_STATE_GET,
        .tx = params,
        .tx_len = sizeof(params),
        .rx = buf,
        .rx_size = 4,
    };
    zassert_equal(scmi_agent_send(m), 0, "transport failed");
}

/* POWER_STATE_GET for a valid domain; returns the reported state */
static uint32_t power_get(uint32_t domain)
{
    uint8_t buf[4];
    struct scmi_msg m;

    power_get_msg(domain, &m, buf);
    zassert_equal(m.status, SCMI_SUCCESS, "get status %d", m.status);
    zassert_equal(m.rx_len, 4, "rx_len %u", (unsigned)m.rx_len);
    return sys_get_le32(buf);
}

/* Before each power test: both domains back ON, fake reset */
static void power_reset(void *fixture)
{
    ARG_UNUSED(fixture);
    fake_return = 0;
    power_set(0, CHIP0, SCMI_POWER_STATE_ON);
    power_set(0, CHIP1, SCMI_POWER_STATE_ON);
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

/* Both domains start ON */
ZTEST(scmi_power, test_both_start_on)
{
    zassert_equal(power_get(CHIP0), SCMI_POWER_STATE_ON, "chip 0 not on");
    zassert_equal(power_get(CHIP1), SCMI_POWER_STATE_ON, "chip 1 not on");
}

/* Chip 0 OFF: hardware told "domain 0, off"; chip 1 stays ON */
ZTEST(scmi_power, test_chip0_off_leaves_chip1_on)
{
    zassert_equal(power_set(0, CHIP0, SCMI_POWER_STATE_OFF), SCMI_SUCCESS, "set off");
    zassert_equal(fake_calls, 1, "hardware calls %d", fake_calls);
    zassert_equal(fake_last_domain, CHIP0, "wrong domain %u", fake_last_domain);
    zassert_false(fake_last_on, "hardware told on");
    zassert_equal(power_get(CHIP0), SCMI_POWER_STATE_OFF, "chip 0 not off");
    zassert_equal(power_get(CHIP1), SCMI_POWER_STATE_ON, "chip 1 changed");
}

/* Chip 1 OFF: hardware told "domain 1, off"; chip 0 stays ON */
ZTEST(scmi_power, test_chip1_off_leaves_chip0_on)
{
    zassert_equal(power_set(0, CHIP1, SCMI_POWER_STATE_OFF), SCMI_SUCCESS, "set off");
    zassert_equal(fake_calls, 1, "hardware calls %d", fake_calls);
    zassert_equal(fake_last_domain, CHIP1, "wrong domain %u", fake_last_domain);
    zassert_false(fake_last_on, "hardware told on");
    zassert_equal(power_get(CHIP1), SCMI_POWER_STATE_OFF, "chip 1 not off");
    zassert_equal(power_get(CHIP0), SCMI_POWER_STATE_ON, "chip 0 changed");
}

/* Both OFF, then only chip 1 back ON */
ZTEST(scmi_power, test_both_off_then_one_on)
{
    power_set(0, CHIP0, SCMI_POWER_STATE_OFF);
    power_set(0, CHIP1, SCMI_POWER_STATE_OFF);
    zassert_equal(power_set(0, CHIP1, SCMI_POWER_STATE_ON), SCMI_SUCCESS, "set on");
    zassert_equal(fake_calls, 3, "hardware calls %d", fake_calls);
    zassert_equal(fake_last_domain, CHIP1, "wrong domain %u", fake_last_domain);
    zassert_true(fake_last_on, "hardware told off");
    zassert_equal(power_get(CHIP0), SCMI_POWER_STATE_OFF, "chip 0 not off");
    zassert_equal(power_get(CHIP1), SCMI_POWER_STATE_ON, "chip 1 not on");
}

/* Already ON: success, but no hardware access (idempotent), per domain */
ZTEST(scmi_power, test_same_state_skips_hardware)
{
    zassert_equal(power_set(0, CHIP0, SCMI_POWER_STATE_ON), SCMI_SUCCESS, "chip 0 on");
    zassert_equal(power_set(0, CHIP1, SCMI_POWER_STATE_ON), SCMI_SUCCESS, "chip 1 on");
    zassert_equal(fake_calls, 0, "hardware touched %d times", fake_calls);
}

/* Chip 0 OFF must not make "chip 1 OFF" look like a no-op */
ZTEST(scmi_power, test_state_tracked_per_domain)
{
    power_set(0, CHIP0, SCMI_POWER_STATE_OFF);
    zassert_equal(power_set(0, CHIP1, SCMI_POWER_STATE_OFF), SCMI_SUCCESS, "set off");
    zassert_equal(fake_calls, 2, "chip 1 skipped: hardware calls %d", fake_calls);
}

/* Hardware fails: HARDWARE_ERROR, and neither domain's state changes */
ZTEST(scmi_power, test_hardware_failure)
{
    fake_return = -EIO;

    zassert_equal(power_set(0, CHIP1, SCMI_POWER_STATE_OFF),
                  SCMI_HARDWARE_ERROR, "failure not reported");
    zassert_equal(power_get(CHIP1), SCMI_POWER_STATE_ON, "state changed despite failure");
    zassert_equal(power_get(CHIP0), SCMI_POWER_STATE_ON, "other domain changed");
}

/* Invalid requests are rejected without touching hardware */
ZTEST(scmi_power, test_unknown_domain)
{
    zassert_equal(power_set(0, LED_POWER_DOMAINS, SCMI_POWER_STATE_OFF),
                  SCMI_NOT_FOUND, "domain %d", LED_POWER_DOMAINS);
    zassert_equal(power_set(0, 0xFFFFFFFF, SCMI_POWER_STATE_OFF),
                  SCMI_NOT_FOUND, "domain 0xFFFFFFFF");
    zassert_equal(fake_calls, 0, "hardware touched");
}

ZTEST(scmi_power, test_get_unknown_domain)
{
    uint8_t buf[4];
    struct scmi_msg m;

    power_get_msg(LED_POWER_DOMAINS, &m, buf);
    zassert_equal(m.status, SCMI_NOT_FOUND, "status %d", m.status);
}

ZTEST(scmi_power, test_invalid_state)
{
    zassert_equal(power_set(0, CHIP0, 0x12345678),
                  SCMI_INVALID_PARAMETERS, "bad state accepted");
    zassert_equal(fake_calls, 0, "hardware touched");
}

ZTEST(scmi_power, test_async_flag_not_supported)
{
    zassert_equal(power_set(1, CHIP0, SCMI_POWER_STATE_OFF),
                  SCMI_NOT_SUPPORTED, "async accepted");
    zassert_equal(fake_calls, 0, "hardware touched");
}

/* ---- Discovery: how many domains, and what they're called ---- */

ZTEST(scmi_power, test_protocol_attributes)
{
    uint8_t buf[16];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_PROTOCOL_ATTRIBUTES,
        .rx = buf,
        .rx_size = sizeof(buf),
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_SUCCESS, "status %d", m.status);
    zassert_equal(m.rx_len, 16, "rx_len %u", (unsigned)m.rx_len);
    zassert_equal(sys_get_le32(&buf[0]) & 0xFFFF, LED_POWER_DOMAINS, "domain count");
    zassert_equal(sys_get_le32(&buf[4]), 0, "stats addr low");
    zassert_equal(sys_get_le32(&buf[8]), 0, "stats addr high");
    zassert_equal(sys_get_le32(&buf[12]), 0, "stats len");
}

ZTEST(scmi_power, test_protocol_attributes_rejects_params)
{
    uint8_t junk[4] = { 0 };
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_PROTOCOL_ATTRIBUTES,
        .tx = junk,
        .tx_len = sizeof(junk),
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    zassert_equal(m.status, SCMI_INVALID_PARAMETERS, "status %d", m.status);
}

/* Send POWER_DOMAIN_ATTRIBUTES; m and buf (20 bytes) filled in for the caller */
static void domain_attrs_msg(uint32_t domain, struct scmi_msg *m, uint8_t buf[20])
{
    uint8_t params[4];

    sys_put_le32(domain, params);
    *m = (struct scmi_msg){
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_POWER_DOMAIN_ATTRIBUTES,
        .tx = params,
        .tx_len = sizeof(params),
        .rx = buf,
        .rx_size = 4 + SCMI_POWER_NAME_LEN,
    };
    zassert_equal(scmi_agent_send(m), 0, "transport failed");
}

/* Both domains: sync only, correct NUL-terminated name, zero padding */
ZTEST(scmi_power, test_domain_attributes)
{
    static const char *const expected[] = { "led_chip0", "led_chip1" };

    for (uint32_t d = 0; d < LED_POWER_DOMAINS; d++) {
        uint8_t buf[4 + SCMI_POWER_NAME_LEN];
        struct scmi_msg m;

        memset(buf, 0xEE, sizeof(buf));   /* so missing padding shows up */
        domain_attrs_msg(d, &m, buf);

        zassert_equal(m.status, SCMI_SUCCESS, "domain %u status %d", d, m.status);
        zassert_equal(m.rx_len, sizeof(buf), "domain %u rx_len %u", d, (unsigned)m.rx_len);
        zassert_equal(sys_get_le32(buf), SCMI_POWER_ATTR_SYNC, "domain %u attributes", d);

        const char *name = (const char *)&buf[4];

        zassert_equal(strcmp(name, expected[d]), 0, "domain %u name '%s'", d, name);
        for (size_t i = strlen(expected[d]); i < SCMI_POWER_NAME_LEN; i++) {
            zassert_equal(buf[4 + i], 0, "domain %u name byte %u not zero", d, (unsigned)i);
        }
    }
}

ZTEST(scmi_power, test_domain_attributes_unknown_domain)
{
    uint8_t buf[4 + SCMI_POWER_NAME_LEN];
    struct scmi_msg m;

    domain_attrs_msg(LED_POWER_DOMAINS, &m, buf);
    zassert_equal(m.status, SCMI_NOT_FOUND, "status %d", m.status);
}

/* What an agent does at startup: count the domains, then use every one */
ZTEST(scmi_power, test_discover_then_control_every_domain)
{
    uint8_t buf[16];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_POWER,
        .message_id = SCMI_MSG_PROTOCOL_ATTRIBUTES,
        .rx = buf,
        .rx_size = sizeof(buf),
    };

    zassert_equal(scmi_agent_send(&m), 0, "transport failed");
    uint32_t count = sys_get_le32(buf) & 0xFFFF;

    for (uint32_t d = 0; d < count; d++) {
        zassert_equal(power_set(0, d, SCMI_POWER_STATE_OFF), SCMI_SUCCESS, "domain %u", d);
        zassert_equal(power_get(d), SCMI_POWER_STATE_OFF, "domain %u not off", d);
    }
    zassert_equal(fake_calls, count, "hardware calls %d", fake_calls);

    /* One past the reported count really doesn't exist */
    zassert_equal(power_set(0, count, SCMI_POWER_STATE_OFF), SCMI_NOT_FOUND, "extra domain");
}

/* ---- Channel ownership ---- */

/* While the platform handles a request, the channel must read BUSY (the
 * agent cleared FREE before ringing). A polling agent relies on this: if
 * FREE were still set, it would stop waiting and read its own request back
 * as the "reply". After the reply, FREE is set again. */
ZTEST(scmi_power, test_channel_busy_during_request)
{
    zassert_equal(power_set(0, CHIP0, SCMI_POWER_STATE_OFF), SCMI_SUCCESS, "set off");
    zassert_equal(fake_calls, 1, "hardware not called");
    zassert_false(fake_chan_status & SCMI_CHAN_FREE,
                  "channel looked FREE while the platform was working");
    zassert_true(scmi_shmem.channel_status & SCMI_CHAN_FREE, "channel left busy");
}
