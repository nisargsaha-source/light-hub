#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include "scmi_channel.h"
#include "scmi_platform.h"
#include "scmi_proto.h"
#include "scmi_base.h"
#include "scmi_power.h"

LOG_MODULE_REGISTER(scmi_platform, LOG_LEVEL_INF);

/* Which handler serves which protocol. Adding a protocol = adding a row. */
struct scmi_protocol_entry {
    uint8_t id;
    scmi_handler_t handler; //storing the functions address not calling it
};

static const struct scmi_protocol_entry protocols[] = {
    { SCMI_PROTOCOL_BASE,  scmi_base_handle },
    { SCMI_PROTOCOL_POWER, scmi_power_handle },
};

static int32_t dispatch(uint32_t hdr, const uint8_t *req, size_t req_len,
                        uint8_t *resp, size_t *resp_len)
{
    uint8_t protocol = scmi_hdr_protocol(hdr);

    for (size_t i = 0; i < ARRAY_SIZE(protocols); i++) {
        if (protocols[i].id == protocol) {
            return protocols[i].handler(scmi_hdr_msg_id(hdr), req, req_len,
                                        resp, resp_len);
        }
    }

    LOG_WRN("Unsupported protocol 0x%02x", protocol);
    return SCMI_NOT_SUPPORTED;
}

static void scmi_platform_thread(void *p1, void *p2, void *p3)
{
    uint8_t req[SCMI_MAX_PAYLOAD];
    uint8_t resp[SCMI_MAX_PAYLOAD - sizeof(uint32_t)];   /* room left after the status word */

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (1) {
        /* Sleep until the agent rings the doorbell */
        k_sem_take(&scmi_doorbell, K_FOREVER);

        /* Barrier: see everything the agent wrote before ringing */
        barrier_dmem_fence_full();

        uint32_t hdr = scmi_shmem.msg_header;
        uint32_t len = scmi_shmem.length;
        size_t resp_len = 0;
        int32_t status;

        if (len < sizeof(uint32_t) || len - sizeof(uint32_t) > SCMI_MAX_PAYLOAD) {
            status = SCMI_INVALID_PARAMETERS;   /* nonsense length: don't trust it */
        } else {
            /* Copy the request OUT first: the reply overwrites the same bytes */
            size_t req_len = len - sizeof(uint32_t);

            memcpy(req, scmi_shmem.msg_payload, req_len);
            status = dispatch(hdr, req, req_len, resp, &resp_len);
        }

        /* Write the reply: status word, then results. The header is left
         * unchanged, so the token is echoed back to the agent. */
        sys_put_le32((uint32_t)status, scmi_shmem.msg_payload);
        if (resp_len > 0) {
            memcpy(&scmi_shmem.msg_payload[sizeof(uint32_t)], resp, resp_len);
        }
        scmi_shmem.length = 2 * sizeof(uint32_t) + resp_len;   /* header + status + results */

        /* Barrier: the reply must be visible before the channel shows "free" */
        barrier_dmem_fence_full();
        scmi_shmem.channel_status = SCMI_CHAN_FREE;

        /* Signal completion only if the agent asked for it */
        if (scmi_shmem.flags & SCMI_FLAG_COMPLETION_IRQ) {
            k_sem_give(&scmi_completion);
        }
    }
}

/* Priority 2: higher than the app's other threads (rx_thread 5, bulb_mgr 7),
 * so requests are answered right away, like a dedicated control processor.
 * Note: main() (priority 0) and ztest's thread run higher than this. */
K_THREAD_DEFINE(scmi_platform_id, 1024, scmi_platform_thread, NULL, NULL, NULL, 2, 0, 0);