#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include "scmi_agent.h"
#include "scmi_channel.h"
#include "scmi_proto.h"

/* The channel holds one message at a time, so a whole exchange
 * (claim, write, ring, wait, read) must not interleave with another caller's */
K_MUTEX_DEFINE(agent_lock);

static uint16_t next_token;

/*Wait for the platform to finish, completion signal or pollingfree bit*/
static int wait_for_reply(bool poll){
    if (!poll){
              return k_sem_take(&scmi_completion, K_MSEC(SCMI_AGENT_TIMEOUT_MS)) == 0
               ? 0 : -ETIMEDOUT;
    }
        /* Polling busy-waits without sleeping. On a real SoC the platform is a
     * separate processor, so it runs anyway. In this single-core version the
     * platform is a thread, so a polling caller must have LOWER priority than
     * the platform thread, or the platform never gets the CPU. */
    int64_t deadline = k_uptime_get() + SCMI_AGENT_TIMEOUT_MS;

    while (!(scmi_shmem.channel_status & SCMI_CHAN_FREE)){
        if (k_uptime_get() > deadline) return -ETIMEDOUT;
        k_busy_wait(10);
    }
    return 0;
}

int scmi_agent_send(struct scmi_msg *msg){
    int ret = 0;
    if(msg->tx_len > SCMI_MAX_PAYLOAD){
        return -EMSGSIZE;
    }

    k_mutex_lock(&agent_lock, K_FOREVER);

    /*channel must be free*/
    if (!(scmi_shmem.channel_status & SCMI_CHAN_FREE)) {
        ret = -EBUSY;
        goto out;
    }

    /*write request into shared memory*/
    uint16_t token = next_token++ & 0x3FF;

    scmi_shmem.msg_header = scmi_hdr_make(msg->protocol_id, msg->message_id, token);
    if (msg->tx_len > 0) {
        memcpy(scmi_shmem.msg_payload, msg->tx, msg->tx_len);
    }
    scmi_shmem.length = sizeof(uint32_t) + msg->tx_len;      /* header + parameters */
    scmi_shmem.flags = msg->poll ? 0 : SCMI_FLAG_COMPLETION_IRQ;

    /* Throw away any late completion from an earlier, timed-out request,
     * so it can't be mistaken for this one's */
    k_sem_reset(&scmi_completion);

    /* Barrier 1: the request written above must be visible to the other
     * processor before it can see the channel marked busy */
    barrier_dmem_fence_full();

    /* Mark busy: clear the FREE bit. Until the platform sets it again, the
     * channel belongs to the platform, and a polling agent keeps waiting. */
    scmi_shmem.channel_status &= ~SCMI_CHAN_FREE;

    /* Barrier 2: "busy" must be visible before the doorbell rings. Otherwise
     * the platform could reply and set FREE, and this late busy write could
     * then land on top of it, leaving the channel stuck busy forever. */
    barrier_dmem_fence_full();

    /*ring doorbell then wait*/
    k_sem_give(&scmi_doorbell);

        ret = wait_for_reply(msg->poll);
    if (ret != 0) {
        goto out;
    }

    /* Barrier: read the reply only after seeing "done" */
    barrier_dmem_fence_full();

        /* 6. Check the reply belongs to this request */
    uint32_t hdr = scmi_shmem.msg_header;
    uint32_t len = scmi_shmem.length;

    if (scmi_hdr_token(hdr) != token || len < 2 * sizeof(uint32_t)) {
        ret = -EPROTO;      /* wrong token, or no room for header + status */
        goto out;
    }

    /* 7. Status word first, then the results */
    msg->status = (int32_t)sys_get_le32(scmi_shmem.msg_payload);
    msg->rx_len = len - 2 * sizeof(uint32_t);

    if (msg->rx_len > msg->rx_size) {
        ret = -EMSGSIZE;    /* caller's buffer too small for the results */
        goto out;
    }
    if (msg->rx_len > 0) {
        memcpy(msg->rx, &scmi_shmem.msg_payload[sizeof(uint32_t)], msg->rx_len);
    }

out:
    k_mutex_unlock(&agent_lock);
    return ret;

}