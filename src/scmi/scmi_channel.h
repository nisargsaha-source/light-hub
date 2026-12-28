#pragma once

#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>


/* Largest payload (request parameters, or reply status + results) */
#define SCMI_MAX_PAYLOAD 64


/* channel_status bits (written by the platform when done, by the agent to claim) */
#define SCMI_CHAN_FREE   BIT(0)
#define SCMI_CHAN_ERROR  BIT(1)

/* flags bits (written by the agent): bit 0 = signal completion, don't make me poll */
#define SCMI_FLAG_COMPLETION_IRQ BIT(0)

/* Shared memory, same layout as the SCMI shared-memory transport.
 * volatile: the "other processor" may change these at any time, so the
 * compiler must re-read them from memory on every access. */
struct scmi_shmem {
    uint32_t          reserved0;                     /* 0x00 */
    volatile uint32_t channel_status;                /* 0x04 */
    uint32_t          reserved1[2];                  /* 0x08 */
    volatile uint32_t flags;                         /* 0x10 */
    volatile uint32_t length;                        /* 0x14: header + payload bytes */
    volatile uint32_t msg_header;                    /* 0x18 */
    uint8_t           msg_payload[SCMI_MAX_PAYLOAD]; /* 0x1C */
};

/* The one shared region, plus the two signals between agent and platform.
 * On a real SoC: a fixed RAM address and two mailbox interrupts. */
extern struct scmi_shmem scmi_shmem;
extern struct k_sem scmi_doorbell;     /* agent -> platform: "message waiting" */
extern struct k_sem scmi_completion;   /* platform -> agent: "reply ready" */