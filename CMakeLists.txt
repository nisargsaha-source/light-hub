# Oldest CMake version this file is written for
cmake_minimum_required(VERSION 3.20.0)
#find the bindings
list(APPEND DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# Pull in Zephyr's build system (kernel, drivers, devicetree, Kconfig).
# HINTS uses ZEPHYR_BASE if it's set; otherwise CMake finds Zephyr
# through the registration from "west zephyr-export".
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

# Name of your project
project(light_hub)

# Add your source files to "app", the target Zephyr creates for your code
target_sources(app PRIVATE
    src/main.c
    src/bulb_mgr.c
    src/packet.c
    src/uart_link.c
    src/protocol.c
    src/bulb_map.c
    src/scmi/scmi_channel.c
    src/scmi/scmi_channel.c
    src/scmi/scmi_platform.c
    src/scmi/scmi_base.c
    src/scmi/scmi_channel.c
    src/scmi/scmi_platform.c
    src/scmi/scmi_base.c
    src/scmi/scmi_agent.c
)

# Driver is only built when the devicetree has PCA9685 chips
target_sources_ifdef(CONFIG_LIGHT_HUB_PCA9685 app PRIVATE src/drivers/pca9685_led.c)
target_include_directories(app PRIVATE 
    src/drivers
    src/scmi
)
