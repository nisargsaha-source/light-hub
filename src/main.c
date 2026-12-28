#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include "scmi_agent.h"
#include "scmi_proto.h"
#include "uart_link.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

int main(void)
{
    int err;

    LOG_INF("Light hub starting");

    err = uart_rx_init();
    if (err) {
        LOG_ERR("UART init failed: %d", err);
        return 0;
    }

    LOG_INF("Ready, waiting for packets");
        /* First SCMI message every agent sends: which Base protocol version? */
    uint8_t buf[4];
    struct scmi_msg m = {
        .protocol_id = SCMI_PROTOCOL_BASE,
        .message_id = SCMI_MSG_PROTOCOL_VERSION,
        .rx = buf,
        .rx_size = sizeof(buf),
    };

    if (scmi_agent_send(&m) == 0 && m.status == SCMI_SUCCESS && m.rx_len == 4) {
        uint32_t ver = sys_get_le32(buf);
        LOG_INF("SCMI platform: Base protocol v%u.%u", ver >> 16, ver & 0xFFFF);
    } else {
        LOG_ERR("SCMI version query failed");
    }

    return 0; /* main ends, but the threads keep running */
}
