# iPod Click Wheel Micro firmware for the ESP32-S3 (ESP-IDF 5.3 or later).
#   ../scripts/fetch_deps.sh
#   idf.py set-target esp32s3
#   idf.py build flash monitor
cmake_minimum_required(VERSION 3.16)

set(LCD ST7789 CACHE STRING "Display driver (only ST7789 on the ESP32-S3)")
if (NOT LCD STREQUAL "ST7789")
    message(FATAL_ERROR "The ESP32-S3 build supports only LCD=ST7789")
endif ()

# Build only what main needs. In particular this keeps ESP-IDF's own FatFs
# component out: it has exFAT disabled, so the project's FatFs is used.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ipodmicro)
