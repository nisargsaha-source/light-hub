#pragma once

#include "scmi_platform.h"

/* Power domain protocol (0x11) version this platform implements: 2.0 */
#define SCMI_POWER_VERSION 0x00020000

int32_t scmi_power_handle(uint8_t msg_id, const uint8_t *req, size_t req_len,
                          uint8_t *resp, size_t *resp_len);
