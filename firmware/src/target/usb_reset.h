/* picotool's USB reset interface (usb_reset.c). */
#pragma once
#include <stdint.h>

#define USB_RESET_SUBCLASS 0x00
#define USB_RESET_PROTOCOL 0x01
#define USB_RESET_ITF      1        /* interface number (MSC is 0)        */
#define USB_MS_VENDOR_CODE 1        /* bRequest for the MS OS 2.0 set     */

uint32_t usb_reset_disable_mask(void);   /* from the last BOOTSEL request */
