#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <errno.h>
#include "scmi_agent.h"
#include "scmi_base.h"
#include "scmi_channel.h"
#include "scmi_proto.h"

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