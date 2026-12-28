#include <stddef.h>
#include <zephyr/kernel.h>
#include "scmi_channel.h"

/* Starts free, so the first request can be sent */
struct scmi_shmem scmi_shmem = {
    .channel_status = SCMI_CHAN_FREE,
};

/* Compile-time checks that the struct matches the standard layout.
 * If padding or a wrong field size ever shifted a field, the build fails. */
BUILD_ASSERT(offsetof(struct scmi_shmem, channel_status) == 0x04, "channel_status offset");
BUILD_ASSERT(offsetof(struct scmi_shmem, flags) == 0x10, "flags offset");
BUILD_ASSERT(offsetof(struct scmi_shmem, length) == 0x14, "length offset");
BUILD_ASSERT(offsetof(struct scmi_shmem, msg_header) == 0x18, "msg_header offset");
BUILD_ASSERT(offsetof(struct scmi_shmem, msg_payload) == 0x1C, "msg_payload offset");

/* K_SEM_DEFINE(name, initial count, maximum count): both start "not signalled" */
K_SEM_DEFINE(scmi_doorbell, 0, 1);
K_SEM_DEFINE(scmi_completion, 0, 1);