set(FW     ${CMAKE_CURRENT_LIST_DIR}/../..)
set(TREMOR ${FW}/third_party/tremor)
set(FATFS  ${FW}/third_party/fatfs/source)
if (NOT EXISTS ${TREMOR}/ivorbisfile.h OR NOT EXISTS ${FATFS}/ff.c)
    message(FATAL_ERROR "Run firmware/scripts/fetch_deps.sh first")
endif ()

file(GLOB CORE_SRC ${FW}/src/core/*.c)
set(ESP_SRC
    ${FW}/src/esp32s3/main.c
    ${FW}/src/esp32s3/hal_esp32s3.c
    ${FW}/src/esp32s3/clickwheel.c
    ${FW}/src/esp32s3/audio_i2s.c
    ${FW}/src/esp32s3/lcd_st7789.c
    ${FW}/src/esp32s3/sd_sdmmc.c
    ${FW}/src/esp32s3/ffsystem.c)
# Portable target files shared with the RP2350 build.
set(SHARED_SRC
    ${FW}/src/target/vfs_fatfs.c
    ${FW}/src/target/usb_msc.c
    ${FW}/src/target/usb_descriptors.c
    ${FW}/src/target/bt_none.c)          # BLE-only radio: no A2DP
set(TREMOR_SRC
    ${TREMOR}/bitwise.c ${TREMOR}/codebook.c ${TREMOR}/dsp.c ${TREMOR}/floor0.c
    ${TREMOR}/floor1.c ${TREMOR}/floor_lookup.c ${TREMOR}/framing.c ${TREMOR}/info.c
    ${TREMOR}/mapping0.c ${TREMOR}/mdct.c ${TREMOR}/misc.c ${TREMOR}/res012.c
    ${TREMOR}/vorbisfile.c)
set(FATFS_SRC ${FATFS}/ff.c ${FATFS}/ffunicode.c)

idf_component_register(
    SRCS ${CORE_SRC} ${ESP_SRC} ${SHARED_SRC} ${TREMOR_SRC} ${FATFS_SRC}
    INCLUDE_DIRS ${FW}/src/esp32s3 ${FW}/src/core ${TREMOR} ${FATFS}
    REQUIRES esp_driver_gpio esp_driver_i2s esp_driver_ledc esp_driver_spi
             esp_driver_sdmmc sdmmc esp_adc esp_timer esp_hw_support freertos)

target_compile_definitions(${COMPONENT_LIB} PRIVATE DISPLAY_${LCD}=1 HAVE_ALLOCA_H=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-parameter)
set_source_files_properties(${TREMOR_SRC} ${FATFS_SRC} PROPERTIES COMPILE_OPTIONS "-w")

# The tinyusb component expects the application to supply tusb_config.h.
idf_component_get_property(tusb_lib espressif__tinyusb COMPONENT_LIB)
target_include_directories(${tusb_lib} PUBLIC ${FW}/src/esp32s3/tusb)
