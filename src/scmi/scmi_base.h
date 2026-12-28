#pragma once

#include "scmi_platform.h"

/* Base protocol (0x10) version this platform implements: 2.0 (major << 16 | minor) */
#define SCMI_BASE_VERSION 0x00020000

int32_t scmi_base_handle(uint8_t msg_id, const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_len);