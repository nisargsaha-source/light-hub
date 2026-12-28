# Integration test: the real bulb manager thread acting as an SCMI agent, the
# real SCMI channel and platform, the real PCA9685 driver, and two emulated
# chips, all running together on native_sim. Nothing in the chain is faked.
cmake_minimum_required(VERSION 3.20.0)

# Let Zephyr find dts/bindings/ at the repo root. Must come before
# find_package, because devicetree is processed during find_package.
list(APPEND DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_bulb_mgr)

# Short name for the repo root, so the paths below stay readable
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

target_sources(app PRIVATE
    src/test_bulb_mgr.c
    ${ROOT}/src/bulb_mgr.c                     # real code under test (the agent),
                                               # also the real led_power_hw_set()
    ${ROOT}/src/bulb_map.c
    ${ROOT}/src/drivers/pca9685_led.c          # real driver, incl. set_power
    ${ROOT}/src/scmi/scmi_channel.c            # shared memory + doorbell/completion
    ${ROOT}/src/scmi/scmi_agent.c              # what bulb_mgr calls to send
    ${ROOT}/src/scmi/scmi_platform.c           # platform thread + protocol table
    ${ROOT}/src/scmi/scmi_base.c               # in the platform's table, so needed to link
    ${ROOT}/src/scmi/scmi_power.c              # POWER_STATE_SET -> led_power_hw_set()
    ${ROOT}/tests/led_driver/src/pca9685_emul.c   # reused, not copied
)
target_include_directories(app PRIVATE
    ${ROOT}/src                  # bulb_*.h, led_power_hw.h
    ${ROOT}/src/drivers          # pca9685_led.h
    ${ROOT}/src/scmi             # scmi_*.h
    ${ROOT}/tests/led_driver/src # pca9685_emul.h
)
