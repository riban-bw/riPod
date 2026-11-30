# iPod Click Wheel Micro firmware for the RP2350.
#   ./scripts/fetch_deps.sh
#   cmake -B build -DPICO_BOARD=pico2 [-DLCD=HD66753]
#   cmake -B build -DPICO_BOARD=pico2_w -DBLUETOOTH=ON     (Bluetooth audio)
#   cmake --build build -j       -> build/ipodmicro.uf2
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Board (pico2 for bring-up; custom board uses the same RP2350A)")
include(pico_sdk_import.cmake)
project(ipodmicro C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(LCD ST7789 CACHE STRING "Display driver: ST7789 (replacement TFT) or HD66753 (original LCD)")
set_property(CACHE LCD PROPERTY STRINGS ST7789 HD66753)
option(BLUETOOTH "Bluetooth audio (A2DP source); needs a CYW43 board such as pico2_w" OFF)

set(TREMOR ${CMAKE_CURRENT_LIST_DIR}/third_party/tremor)
set(FATFS  ${CMAKE_CURRENT_LIST_DIR}/third_party/fatfs/source)
if (NOT EXISTS ${TREMOR}/ivorbisfile.h OR NOT EXISTS ${FATFS}/ff.c)
    message(FATAL_ERROR "Run scripts/fetch_deps.sh first")
endif ()

file(GLOB CORE_SRC ${CMAKE_CURRENT_LIST_DIR}/src/core/*.c)
set(TARGET_SRC
    src/target/main.c
    src/target/hal_rp2350.c
    src/target/clickwheel.c
    src/target/audio_i2s.c
    src/target/lcd_st7789.c
    src/target/lcd_hd66753.c
    src/target/sd_spi.c
    src/target/vfs_fatfs.c
    src/target/ffsystem.c
    src/target/usb_msc.c
    src/target/usb_descriptors.c)
if (BLUETOOTH)
    if (NOT PICO_CYW43_SUPPORTED)
        message(FATAL_ERROR "BLUETOOTH=ON needs a board with a CYW43 radio, e.g. -DPICO_BOARD=pico2_w")
    endif ()
    if (LCD STREQUAL "HD66753")
        message(FATAL_ERROR "BLUETOOTH=ON is not compatible with LCD=HD66753 (pin conflict)")
    endif ()
    list(APPEND TARGET_SRC src/target/bt_a2dp.c)
else ()
    list(APPEND TARGET_SRC src/target/bt_none.c)
endif ()
set(TREMOR_SRC
    ${TREMOR}/bitwise.c ${TREMOR}/codebook.c ${TREMOR}/dsp.c ${TREMOR}/floor0.c
    ${TREMOR}/floor1.c ${TREMOR}/floor_lookup.c ${TREMOR}/framing.c ${TREMOR}/info.c
    ${TREMOR}/mapping0.c ${TREMOR}/mdct.c ${TREMOR}/misc.c ${TREMOR}/res012.c
    ${TREMOR}/vorbisfile.c)
set(FATFS_SRC ${FATFS}/ff.c ${FATFS}/ffunicode.c)

add_executable(ipodmicro ${CORE_SRC} ${TARGET_SRC} ${TREMOR_SRC} ${FATFS_SRC})

pico_generate_pio_header(ipodmicro ${CMAKE_CURRENT_LIST_DIR}/src/target/clickwheel.pio)
pico_generate_pio_header(ipodmicro ${CMAKE_CURRENT_LIST_DIR}/src/target/audio_i2s.pio)

target_include_directories(ipodmicro PRIVATE
    src/core src/target ${TREMOR} ${FATFS})

target_compile_definitions(ipodmicro PRIVATE
    DISPLAY_${LCD}=1
    HAVE_ALLOCA_H=1
    PICO_STACK_SIZE=0x4000          # core 0: directory walk + UI
    PICO_DEFAULT_UART_TX_PIN=0
    PICO_DEFAULT_UART_RX_PIN=1)

if (BLUETOOTH)
    target_compile_definitions(ipodmicro PRIVATE BLUETOOTH=1)
    target_include_directories(ipodmicro PRIVATE src/target/bt)    # btstack_config.h
    target_link_libraries(ipodmicro
        pico_cyw43_arch_threadsafe_background
        pico_btstack_classic pico_btstack_sbc_encoder pico_btstack_cyw43
        pico_flash)
endif ()

target_compile_options(ipodmicro PRIVATE -O2 -Wall -Wno-unused-parameter)
set_source_files_properties(${TREMOR_SRC} ${FATFS_SRC} PROPERTIES COMPILE_OPTIONS "-w")

target_link_libraries(ipodmicro
    pico_stdlib pico_multicore
    hardware_spi hardware_dma hardware_pio hardware_pwm hardware_adc hardware_clocks
    tinyusb_device)

pico_enable_stdio_uart(ipodmicro 1)
pico_enable_stdio_usb(ipodmicro 0)
pico_add_extra_outputs(ipodmicro)
