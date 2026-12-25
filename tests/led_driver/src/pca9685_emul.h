#pragma once
#include <stdint.h>
#include <zephyr/drivers/emul.h>

/*Read a register from the emulated chip(test-only)*/
uint8_t pca9685_emul_get_reg(const struct emul *target, uint8_t reg);