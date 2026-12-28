#pragma once

#include <stddef.h>
#include <stdint.h>

/* A protocol's message handler.
 *   msg_id, req, req_len: the request
 *   resp: buffer for results (SCMI_MAX_PAYLOAD - 4 bytes); set *resp_len
 * Returns an SCMI status code (SCMI_SUCCESS, SCMI_NOT_SUPPORTED, ...). */
typedef int32_t (*scmi_handler_t)(uint8_t msg_id, const uint8_t *req, size_t req_len,
                                  uint8_t *resp, size_t *resp_len);