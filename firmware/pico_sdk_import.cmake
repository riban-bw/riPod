# Locate the Raspberry Pi Pico SDK (>= 2.1 for RP2350).
# Set PICO_SDK_PATH, or pass -DPICO_SDK_FETCH_FROM_GIT=ON to download it.
if (DEFINED ENV{PICO_SDK_PATH} AND (NOT PICO_SDK_PATH))
    set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})
endif ()
if (NOT PICO_SDK_PATH AND PICO_SDK_FETCH_FROM_GIT)
    include(FetchContent)
    FetchContent_Declare(pico_sdk
        GIT_REPOSITORY https://github.com/raspberrypi/pico-sdk
        GIT_TAG 2.1.1
        GIT_SUBMODULES_RECURSE FALSE)
    FetchContent_GetProperties(pico_sdk)
    if (NOT pico_sdk_POPULATED)
        FetchContent_Populate(pico_sdk)
        execute_process(COMMAND git submodule update --init lib/tinyusb
                        WORKING_DIRECTORY ${pico_sdk_SOURCE_DIR})
    endif ()
    set(PICO_SDK_PATH ${pico_sdk_SOURCE_DIR})
endif ()
if (NOT PICO_SDK_PATH)
    message(FATAL_ERROR "Set PICO_SDK_PATH or -DPICO_SDK_FETCH_FROM_GIT=ON")
endif ()
get_filename_component(PICO_SDK_PATH "${PICO_SDK_PATH}" REALPATH)
set(PICO_SDK_INIT_CMAKE_FILE ${PICO_SDK_PATH}/pico_sdk_init.cmake)
if (NOT EXISTS ${PICO_SDK_INIT_CMAKE_FILE})
    message(FATAL_ERROR "${PICO_SDK_PATH} does not appear to contain the Pico SDK")
endif ()
include(${PICO_SDK_INIT_CMAKE_FILE})
