#pragma once

#include <stdint.h>

/*Protocol IDs(SCMI numbering)*/
#define SCMI_PROTOCOL_BASE 0x10
#define SCMI_PROTOCOL_POWER 0x11

/*Message 0 of every protocol*/
#define SCMI_MSG_PROTOCOL_VERSION 0x00

/* Power domain protocol (0x11) messages */
#define SCMI_MSG_POWER_STATE_SET  0x04
#define SCMI_MSG_POWER_STATE_GET  0x05

/* Power state values (SCMI encoding: bit 30 = "context lost" = off) */
#define SCMI_POWER_STATE_ON   0x00000000
#define SCMI_POWER_STATE_OFF  0x40000000

/* Power domains on this platform */
#define SCMI_POWER_DOMAIN_LEDS  0

/*Status codes: the first 32-bit word of every reply*/
#define SCMI_SUCCESS 0
#define SCMI_NOT_SUPPORTED -1
#define SCMI_INVALID_PARAMETERS -2
#define SCMI_DENIED -3
#define SCMI_NOT_FOUND -4
#define SCMI_OUT_OF_RANGE -5
#define SCMI_BUSY -6
#define SCMI_GENERIC_ERROR      -8
#define SCMI_HARDWARE_ERROR     -9

/*32-bit message header:
bits 7:0 message id
bits 9:8 message type (0=command, always 0 here)
bits 17:10 protocol id
bits 27:18 token (10 bits, wraps at 1024)
bits 31:28 reserved
*/
static inline uint32_t scmi_hdr_make(uint8_t protocol, uint8_t msg_id, uint16_t token){
    return ((uint32_t)msg_id) | ((uint32_t)protocol <<10) | (((uint32_t)token & 0x3FF) <<18);

}

static inline uint8_t scmi_hdr_msg_id(uint32_t hdr)   { return hdr & 0xFF; }
static inline uint8_t scmi_hdr_protocol(uint32_t hdr) { return (hdr >> 10) & 0xFF; }
static inline uint16_t scmi_hdr_token(uint32_t hdr)   { return (hdr >> 18) & 0x3FF; }