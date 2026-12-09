# riPod firmware for the Pimoroni Pico LiPo 2 XL W (RP2350B + RM2 radio).
#   ./scripts/fetch_deps.sh
#   cmake -B build              (needs PICO_SDK_PATH, Pico SDK 2.2.0 or later)
#   cmake --build build -j       -> build/ripod.uf2
cmake_minimum_required(VERSION 3.13)

# The board header is in boards/ until a Pico SDK release includes it.
set(PICO_BOARD pimoroni_pico_lipo2xl_w)
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
include(pico_sdk_import.cmake)
project(ripod C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

if (PICO_SDK_VERSION_STRING VERSION_LESS "2.2.0")
    message(FATAL_ERROR "Pico SDK 2.2.0 or later is required (found ${PICO_SDK_VERSION_STRING})")
endif ()
# These targets only exist when the SDK's lib/ submodules are populated.
foreach (lib tinyusb_device pico_cyw43_arch_lwip_threadsafe_background pico_btstack_classic)
    if (NOT TARGET ${lib})
        message(FATAL_ERROR "Pico SDK at ${PICO_SDK_PATH} lacks ${lib}: "
            "run 'git submodule update --init' there (a release tarball has no submodules)")
    endif ()
endforeach ()

set(TREMOR ${CMAKE_CURRENT_LIST_DIR}/third_party/tremor)
set(FATFS  ${CMAKE_CURRENT_LIST_DIR}/third_party/fatfs/source)
set(DECODERS ${CMAKE_CURRENT_LIST_DIR}/third_party/minimp3 ${CMAKE_CURRENT_LIST_DIR}/third_party/dr_libs)
if (NOT EXISTS ${TREMOR}/ivorbisfile.h OR NOT EXISTS ${FATFS}/ff.c OR
    NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/third_party/minimp3/minimp3.h OR
    NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/third_party/dr_libs/dr_flac.h)
    message(FATAL_ERROR "Run scripts/fetch_deps.sh first")
endif ()

file(GLOB CORE_SRC ${CMAKE_CURRENT_LIST_DIR}/src/core/*.c)
set(TARGET_SRC
    src/target/main.c
    src/target/hal_rp2350.c
    src/target/clickwheel.c
    src/target/audio_i2s.c
    src/target/usb_reset.c
    src/target/lcd_st7789.c
    src/target/sd_spi.c
    src/target/vfs_fatfs.c
    src/target/ffsystem.c
    src/target/usb_msc.c
    src/target/usb_descriptors.c
    src/target/bt_a2dp.c
    src/target/wifi.c
    src/target/fwflash.c
    src/target/usb_fwdisk.c
    src/target/diag.c)
set(TREMOR_SRC
    ${TREMOR}/bitwise.c ${TREMOR}/codebook.c ${TREMOR}/dsp.c ${TREMOR}/floor0.c
    ${TREMOR}/floor1.c ${TREMOR}/floor_lookup.c ${TREMOR}/framing.c ${TREMOR}/info.c
    ${TREMOR}/mapping0.c ${TREMOR}/mdct.c ${TREMOR}/misc.c ${TREMOR}/res012.c
    ${TREMOR}/vorbisfile.c)
set(FATFS_SRC ${FATFS}/ff.c ${FATFS}/ffunicode.c)

add_executable(ripod ${CORE_SRC} ${TARGET_SRC} ${TREMOR_SRC} ${FATFS_SRC})

pico_generate_pio_header(ripod ${CMAKE_CURRENT_LIST_DIR}/src/target/clickwheel.pio)
pico_generate_pio_header(ripod ${CMAKE_CURRENT_LIST_DIR}/src/target/audio_i2s.pio)

target_include_directories(ripod PRIVATE
    src/core src/target src/target/bt src/target/net ${TREMOR} ${FATFS} ${DECODERS})
    # bt/: btstack_config.h, net/: lwipopts.h

# Core 0's 16 KB stack is set up in main.c (the linker script's 4 KB
# scratch bank is too small), core 1's 48 KB stack in main.c too.
target_compile_definitions(ripod PRIVATE HAVE_ALLOCA_H=1
    # Every image is "try before you buy": after an update the bootrom runs
    # it once on trial, and it must confirm itself (src/target/fwflash.c).
    PICO_CRT0_IMAGE_TYPE_TBYB=1)

target_compile_options(ripod PRIVATE -O2 -Wall -Wno-unused-parameter)
set_source_files_properties(${TREMOR_SRC} ${FATFS_SRC} src/core/codec_impl.c
                            PROPERTIES COMPILE_OPTIONS "-w")

target_link_libraries(ripod
    pico_stdlib pico_multicore pico_flash
    hardware_spi hardware_dma hardware_pio hardware_pwm hardware_adc
    hardware_clocks hardware_powman hardware_xip_cache hardware_flash boot_uf2_headers
    tinyusb_device
    pico_cyw43_arch_lwip_threadsafe_background  # Bluetooth + Wi-Fi (lwIP), background context
    pico_lwip_mdns
    pico_btstack_classic pico_btstack_sbc_encoder pico_btstack_cyw43)

pico_enable_stdio_uart(ripod 1)
pico_enable_stdio_usb(ripod 0)
pico_add_extra_outputs(ripod)

# The partition table (two 4 MB firmware partitions, A and B), as pt.uf2.
# Loaded once over USB before ripod.uf2; it lets the firmware update itself
# over Wi-Fi (docs/FIRMWARE.md, "Updating the firmware").
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/pt.uf2
    COMMAND picotool partition create ${CMAKE_CURRENT_LIST_DIR}/pt.json
            ${CMAKE_CURRENT_BINARY_DIR}/pt.uf2
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/pt.json
    COMMENT "Partition table pt.uf2")
add_custom_target(ripod_pt ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/pt.uf2)
add_dependencies(ripod_pt ripod)      # ripod's outputs find picotool first
