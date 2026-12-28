#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SCMI_AGENT_TIMEOUT_MS 100

/* One request/reply exchange */
struct scmi_msg {
    /* filled in by the caller */
    uint8_t protocol_id;
    uint8_t message_id;
    const uint8_t *tx;      /* request parameters (may be NULL if tx_len is 0) */
    size_t tx_len;
    uint8_t *rx;            /* buffer for reply results (after the status word) */
    size_t rx_size;
    bool poll;              /* true: poll the free bit instead of waiting for completion */

    /* filled in by scmi_agent_send() */
    int32_t status;         /* SCMI status from the platform */
    size_t rx_len;          /* bytes of results copied into rx */
};

/* Send one message and wait for the reply.
 * Returns 0 if the exchange worked (check msg->status for the platform's answer),
 * or a negative errno: -EMSGSIZE (too big), -EBUSY (channel stuck),
 * -ETIMEDOUT (no reply), -EPROTO (malformed reply or wrong token). */
int scmi_agent_send(struct scmi_msg *msg);