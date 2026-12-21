# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

# ODELIC_FLAVOR selects the firmware: "matter" (default, needs esp-matter), "mqtt" (plain ESP-IDF) or "zigbee" (plain
# ESP-IDF plus the Zigbee component). scripts/build.sh sets it.
if(NOT DEFINED ODELIC_FLAVOR)
    set(ODELIC_FLAVOR matter)
endif()
if(NOT ODELIC_FLAVOR STREQUAL "matter" AND NOT ODELIC_FLAVOR STREQUAL "mqtt" AND NOT ODELIC_FLAVOR STREQUAL "zigbee")
    message(FATAL_ERROR "ODELIC_FLAVOR must be matter, mqtt or zigbee")
endif()

# The firmware version shown on the web page and stored in the image. It lives in version.txt, which a release changes
# (or CI writes) before building; the environment variable ODELIC_VERSION overrides it for one build (scripts/build.sh,
# scripts/docker-build.sh and docker/Dockerfile pass it on).
if(DEFINED ENV{ODELIC_VERSION} AND NOT "$ENV{ODELIC_VERSION}" STREQUAL "")
    set(PROJECT_VER "$ENV{ODELIC_VERSION}")
else()
    file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/version.txt" PROJECT_VER LIMIT_COUNT 1)
endif()
string(STRIP "${PROJECT_VER}" PROJECT_VER)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/version.txt")
set(PROJECT_VER_NUMBER 1)

if(ODELIC_FLAVOR STREQUAL "matter")
    if(NOT DEFINED ENV{ESP_MATTER_PATH})
        message(FATAL_ERROR "Please set ESP_MATTER_PATH to the path of esp-matter repo")
    endif(NOT DEFINED ENV{ESP_MATTER_PATH})

    if(NOT DEFINED ENV{ESP_MATTER_DEVICE_PATH})
        # No board drivers needed: this firmware only reads the BOOT button directly.
        set(ENV{ESP_MATTER_DEVICE_PATH} $ENV{ESP_MATTER_PATH}/device_hal/device/hollow)
    endif()

    set(ESP_MATTER_PATH $ENV{ESP_MATTER_PATH})
    set(MATTER_SDK_PATH ${ESP_MATTER_PATH}/connectedhomeip/connectedhomeip)
endif()

# This should be done before using the IDF_TARGET variable.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

if(ODELIC_FLAVOR STREQUAL "matter")
    include(${ESP_MATTER_PATH}/examples/common/cmake_common/components_include.cmake)
    include($ENV{ESP_MATTER_DEVICE_PATH}/esp_matter_device.cmake)

    set(EXTRA_COMPONENT_DIRS
        "${ESP_MATTER_PATH}/examples/common"
        "${MATTER_SDK_PATH}/config/esp32/components"
        "${ESP_MATTER_PATH}/components"
        "${ESP_MATTER_PATH}/device_hal/device"
        ${extra_components_dirs_append})
endif()

if(ODELIC_FLAVOR STREQUAL "zigbee")
    # The Zigbee SDK is a dependency of this component only, so the other firmwares never download it.
    set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/zigbee_sdk")
endif()

project(odelic_${ODELIC_FLAVOR})

if(ODELIC_FLAVOR STREQUAL "matter")
    idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H;-Wno-overloaded-virtual" APPEND)
else()
    idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os" APPEND)
endif()
idf_build_set_property(C_COMPILE_OPTIONS "-Os" APPEND)
# For RISCV chips, project_include.cmake sets -Wno-format, but does not clear various
# flags that depend on -Wformat
idf_build_set_property(COMPILE_OPTIONS "-Wno-format-nonliteral;-Wno-format-security" APPEND)
