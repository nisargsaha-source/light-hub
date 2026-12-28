#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include "scmi_base.h"
#include "scmi_proto.h"

/* Base protocol: the first thing every agent asks */
int32_t scmi_base_handle(uint8_t msg_id, const uint8_t *req, size_t req_len,
                         uint8_t *resp, size_t *resp_len)
{
    ARG_UNUSED(req);

    switch (msg_id) {
    case SCMI_MSG_PROTOCOL_VERSION:
        if (req_len != 0) {
            return SCMI_INVALID_PARAMETERS;   /* this message takes no parameters */
        }
        sys_put_le32(SCMI_BASE_VERSION, resp);
        *resp_len = sizeof(uint32_t);
        return SCMI_SUCCESS;

    default:
        return SCMI_NOT_SUPPORTED;
    }
}