/* Emulated PCA9685: test-only stand-in for the real chip.
 * It attaches to the same devicetree node as the driver, so the emulated
 * I2C bus routes every transfer for 0x40 here. */
#define DT_DRV_COMPAT lighthub_pca9685_led

#include <zephyr/device.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/i2c_emul.h>
#include <string.h>
#include "pca9685_emul.h"

#define PCA9685_MODE1_POWER_ON 0x11   /* datasheet reset value: SLEEP=1, ALLCALL=1 */

/* The chip's state: 256 registers, like the real register map */
struct pca9685_emul_data {
    uint8_t regs[256];
};

/* Called by the emulated I2C bus for every transfer addressed to this chip */
static int pca9685_emul_transfer(const struct emul *target, struct i2c_msg *msgs,
                                 int num_msgs, int addr)
{
    struct pca9685_emul_data *data = target->data;
    bool have_ptr = false;   /* has the first written byte (register pointer) arrived? */
    uint8_t ptr = 0;         /* register pointer; uint8_t wraps at 256 like regs[] */

    ARG_UNUSED(addr);

    for (int m = 0; m < num_msgs; m++) {
        struct i2c_msg *msg = &msgs[m];

        if (msg->flags & I2C_MSG_READ) {
            /* Read: hand back registers starting at the pointer */
            for (uint32_t i = 0; i < msg->len; i++) {
                msg->buf[i] = data->regs[ptr++];
            }
        } else {
            /* Write: first byte overall sets the pointer, the rest are data */
            for (uint32_t i = 0; i < msg->len; i++) {
                if (!have_ptr) {
                    ptr = msg->buf[i];
                    have_ptr = true;
                }else {
                    uint8_t reg = ptr++;               /* auto-increment */

                    data->regs[reg] = msg->buf[i];

                    /* Real chip: MODE1's RESTART bit (bit 7) clears itself */
                    if (reg == 0x00) {
                        data->regs[0x00] &= ~0x80;
                    }
                }
            }
        }
    }
    return 0;
}

/* Runs once at boot: put the chip in its power-on state */
static int pca9685_emul_init(const struct emul *target, const struct device *parent)
{
    struct pca9685_emul_data *data = target->data;

    ARG_UNUSED(parent);
    memset(data->regs, 0, sizeof(data->regs));
    data->regs[0x00] = PCA9685_MODE1_POWER_ON;
    return 0;
}

/* Test hook: lets tests look inside the chip */
uint8_t pca9685_emul_get_reg(const struct emul *target, uint8_t reg)
{
    const struct pca9685_emul_data *data = target->data;
    return data->regs[reg];
}

static const struct i2c_emul_api pca9685_emul_api = {
    .transfer = pca9685_emul_transfer,
};

/* One emulated chip (with its own 256 registers) per devicetree node */
#define PCA9685_EMUL_DEFINE(inst)                                       \
    static struct pca9685_emul_data pca9685_emul_data_##inst;           \
    EMUL_DT_INST_DEFINE(inst, pca9685_emul_init,                        \
                        &pca9685_emul_data_##inst, NULL,                \
                        &pca9685_emul_api, NULL);

DT_INST_FOREACH_STATUS_OKAY(PCA9685_EMUL_DEFINE) 
//It means: "for every enabled devicetree node with my compatible, paste PCA9685_EMUL_DEFINE(n), with n set to that node's instance number."