# Integration test: the real bulb manager thread, bulb_map, the real
# PCA9685 driver, and two emulated chips, all running together on native_sim.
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
    ${ROOT}/src/bulb_mgr.c                     # real code under test
    ${ROOT}/src/bulb_map.c
    ${ROOT}/src/drivers/pca9685_led.c
    ${ROOT}/tests/led_driver/src/pca9685_emul.c   # reused, not copied
)
target_include_directories(app PRIVATE
    ${ROOT}/src
    ${ROOT}/src/drivers
    ${ROOT}/tests/led_driver/src
)