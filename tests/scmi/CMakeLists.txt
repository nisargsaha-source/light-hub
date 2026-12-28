cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_scmi)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# The real agent, channel, platform, Base and Power protocols.
# Only led_power_hw_set() is faked (in test_scmi.c); bulb_mgr.c is left out.
target_sources(app PRIVATE
    src/test_scmi.c
    ${ROOT}/src/scmi/scmi_channel.c
    ${ROOT}/src/scmi/scmi_agent.c
    ${ROOT}/src/scmi/scmi_platform.c
    ${ROOT}/src/scmi/scmi_base.c
    ${ROOT}/src/scmi/scmi_power.c
)
target_include_directories(app PRIVATE ${ROOT}/src/scmi ${ROOT}/src)