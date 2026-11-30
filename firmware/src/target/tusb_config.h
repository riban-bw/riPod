#pragma once
/* TinyUSB: device mode, one mass-storage interface (iPod-style disk mode). */
#ifndef CFG_TUSB_MCU                 /* normally set by the Pico SDK */
#define CFG_TUSB_MCU               OPT_MCU_RP2040
#endif
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS                OPT_OS_PICO
#endif
#define CFG_TUSB_RHPORT0_MODE      OPT_MODE_DEVICE
#define CFG_TUD_ENABLED            1
#define CFG_TUD_ENDPOINT0_SIZE     64
#define CFG_TUD_MSC                1
#define CFG_TUD_CDC                0
#define CFG_TUD_HID                0
#define CFG_TUD_MIDI               0
#define CFG_TUD_VENDOR             0
#define CFG_TUD_MSC_EP_BUFSIZE     4096
