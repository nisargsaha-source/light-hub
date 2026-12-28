/* PCA9685 16-channel PWM chip, used to drive RGB bulbs.
 * Each bulb uses 3 outputs (R, G, B), so one chip drives 5 bulbs.
 * One instance of this driver is created per devicetree node with
 * compatible = "lighthub,pca9685-led". */
#define DT_DRV_COMPAT lighthub_pca9685_led

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>
#include "pca9685_led.h"

LOG_MODULE_REGISTER(pca9685_led, LOG_LEVEL_INF);

/* ---- Registers and bits, from the PCA9685 datasheet ---- */

#define PCA9685_REG_MODE1       0x00
#define PCA9685_MODE1_AI        0x20   /* bit 5: auto-increment (bursts fill consecutive registers) */
#define PCA9685_MODE1_SLEEP     0x10   /* bit 4: oscillator off, outputs off */
#define PCA9685_MODE1_RESTART   0x80   /* bit 7: write 1 to resume PWM after waking */

#define PCA9685_REG_LED0_ON_L   0x06   /* output 0's first register */
#define PCA9685_REGS_PER_CH     4      /* ON_L, ON_H, OFF_L, OFF_H */
#define PCA9685_CH_PER_BULB     3      /* R, G, B */
#define PCA9685_BYTES_PER_BULB  (PCA9685_REGS_PER_CH * PCA9685_CH_PER_BULB)   /* 12 */

#define PCA9685_FULL_BIT        0x10   /* bit 4 of ON_H / OFF_H: fully on / fully off */
#define PCA9685_PWM_MAX         4095   /* 12-bit counter maximum */

/* ---- Per-chip configuration, from devicetree ---- */

struct pca9685_config {
    struct i2c_dt_spec i2c;   /* which I2C bus, and this chip's address on it */
};

/* ---- Init: runs automatically at boot, once per chip ---- */

static int pca9685_init(const struct device *dev)
{
    const struct pca9685_config *cfg = dev->config;

    if (!i2c_is_ready_dt(&cfg->i2c)) {
        LOG_ERR("I2C bus not ready");
        return -ENODEV;
    }

    /* The chip powers up asleep (MODE1 = 0x11). Wake it, with auto-increment on. */
    int ret = i2c_reg_write_byte_dt(&cfg->i2c, PCA9685_REG_MODE1, PCA9685_MODE1_AI);
    if (ret) {
        LOG_ERR("MODE1 write failed: %d", ret);
        return ret;
    }

    k_busy_wait(500);   /* oscillator needs up to 500 us after waking */
    LOG_INF("PCA9685 at 0x%02x ready", cfg->i2c.addr);
    return 0;
}

/* ---- Color encoding ---- */

/* Turn a 0-255 brightness into one output's 4 registers:
 * out[0] = ON_L, out[1] = ON_H, out[2] = OFF_L, out[3] = OFF_H.
 * Every pulse starts at count 0 (ON = 0), so OFF alone sets the brightness. */
static void encode_channel(uint8_t value, uint8_t out[4])
{
    out[0] = 0;
    out[1] = 0;
    out[2] = 0;
    out[3] = 0;

    if (value == 0) {
        out[3] = PCA9685_FULL_BIT;               /* fully off */
    } else if (value == 255) {
        out[1] = PCA9685_FULL_BIT;               /* fully on */
    } else {
        /* scale 1..254 onto the 12-bit counter; uint32_t since 254*4095 > 65535 */
        uint32_t pwm = (uint32_t)value * PCA9685_PWM_MAX / 255;

        out[2] = pwm & 0xFF;                     /* OFF_L: low 8 bits */
        out[3] = (pwm >> 8) & 0x0F;              /* OFF_H: high 4 bits */
    }
}

/* ---- Public API ---- */

int pca9685_set_rgb(const struct device *dev, uint8_t bulb,
                    uint8_t r, uint8_t g, uint8_t b)
{
    const struct pca9685_config *cfg = dev->config;
    uint8_t buf[PCA9685_BYTES_PER_BULB];

    if (bulb >= PCA9685_BULBS_PER_CHIP) {
        return -EINVAL;
    }

    /* Bulb uses 3 outputs in a row: R, G, B, 4 registers each */
    encode_channel(r, &buf[0]);
    encode_channel(g, &buf[4]);
    encode_channel(b, &buf[8]);

    /* First register of this bulb's red output */
    uint8_t start = PCA9685_REG_LED0_ON_L + bulb * PCA9685_BYTES_PER_BULB;

    /* One transaction: auto-increment fills all 12 registers, so the
     * color changes at once instead of channel by channel */
    int ret = i2c_burst_write_dt(&cfg->i2c, start, buf, sizeof(buf));
    if (ret) {
        LOG_ERR("Bulb %u write failed: %d", bulb, ret);
        return ret;
    }

    LOG_DBG("Bulb %u -> R=%u G=%u B=%u", bulb, r, g, b);
    return 0;
}

int pca9685_set_power(const struct device *dev, bool on)
{
    const struct pca9685_config *cfg = dev->config;
    int ret;

    if (!on) {
        /* Sleep: set SLEEP, and keep auto-increment on. Writing MODE1
         * replaces the whole register, so any bit left out turns off. */
        ret = i2c_reg_write_byte_dt(&cfg->i2c, PCA9685_REG_MODE1,
                                    PCA9685_MODE1_AI | PCA9685_MODE1_SLEEP);
        if (ret) {
            LOG_ERR("Sleep failed: %d", ret);
        }
        return ret;
    }

    /* Wake, following the datasheet's restart sequence:
     * 1. clear SLEEP */
    ret = i2c_reg_write_byte_dt(&cfg->i2c, PCA9685_REG_MODE1, PCA9685_MODE1_AI);
    if (ret) {
        LOG_ERR("Wake failed: %d", ret);
        return ret;
    }

    /* 2. oscillator needs up to 500 us to start */
    k_busy_wait(500);

    /* 3. resume the PWM outputs with their previous values
     *    (the chip clears RESTART by itself afterwards) */
    ret = i2c_reg_write_byte_dt(&cfg->i2c, PCA9685_REG_MODE1,
                                PCA9685_MODE1_AI | PCA9685_MODE1_RESTART);
    if (ret) {
        LOG_ERR("Restart failed: %d", ret);
    }
    return ret;
}

/* ---- Device definition: one config + one device per devicetree node ---- */

#define PCA9685_DEFINE(inst)                                            \
    static const struct pca9685_config pca9685_cfg_##inst = {           \
        .i2c = I2C_DT_SPEC_INST_GET(inst),                              \
    };                                                                  \
    DEVICE_DT_INST_DEFINE(inst, pca9685_init, NULL, NULL,               \
                          &pca9685_cfg_##inst, POST_KERNEL, 90, NULL);

DT_INST_FOREACH_STATUS_OKAY(PCA9685_DEFINE)