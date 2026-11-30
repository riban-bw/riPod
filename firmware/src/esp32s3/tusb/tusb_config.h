#pragma once
/* TinyUSB on the ESP32-S3: device mode, one mass-storage interface
 * (iPod-style disk mode). CFG_TUSB_MCU comes from the tinyusb component. */
#define CFG_TUSB_OS                OPT_OS_FREERTOS
#define CFG_TUSB_OS_INC_PATH       freertos/
#define CFG_TUSB_RHPORT0_MODE      OPT_MODE_DEVICE
#define CFG_TUSB_MEM_ALIGN         __attribute__((aligned(4)))
#define CFG_TUD_ENABLED            1
#define CFG_TUD_ENDPOINT0_SIZE     64
#define CFG_TUD_MSC                1
#define CFG_TUD_CDC                0
#define CFG_TUD_HID                0
#define CFG_TUD_MIDI               0
#define CFG_TUD_VENDOR             0
#define CFG_TUD_MSC_EP_BUFSIZE     4096
