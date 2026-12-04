/* USB descriptors: disk mode (MSC, interface 0) and picotool's reset
 * interface (interface 1, usb_reset.c). VID/PID 0x1209/0x0001 is the pid.codes
 * test ID for private use; request your own from pid.codes before
 * distributing devices. */
#include <string.h>
#include "tusb.h"
#include "usb_reset.h"

static const tusb_desc_device_t dev = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210,                        /* 2.1: has a BOS descriptor */
    .bDeviceClass = 0, .bDeviceSubClass = 0, .bDeviceProtocol = 0,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x1209, .idProduct = 0x0001, .bcdDevice = 0x0100,
    .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void) { return (uint8_t const *)&dev; }

#define EPNUM_MSC_OUT 0x01
#define EPNUM_MSC_IN  0x81
#define RESET_ITF_LEN 9
#define CONFIG_LEN    (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN + RESET_ITF_LEN)

static const uint8_t cfg[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, CONFIG_LEN, 0x00, 500),
    TUD_MSC_DESCRIPTOR(0, 0, EPNUM_MSC_OUT, EPNUM_MSC_IN, 64),
    /* reset interface: no endpoints, control requests only */
    RESET_ITF_LEN, TUSB_DESC_INTERFACE, USB_RESET_ITF, 0, 0,
    TUSB_CLASS_VENDOR_SPECIFIC, USB_RESET_SUBCLASS, USB_RESET_PROTOCOL, 4,
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index) { (void)index; return cfg; }

/* Microsoft OS 2.0 descriptors, so Windows binds WinUSB to the reset
 * interface by itself and picotool can open it (no Zadig). Same set as
 * the SDK's, for interface 1. */
#define BOS_LEN       (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)
#define MS_OS_20_LEN  166

static const uint8_t bos[] = {
    TUD_BOS_DESCRIPTOR(BOS_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_LEN, USB_MS_VENDOR_CODE),
};

uint8_t const *tud_descriptor_bos_cb(void) { return bos; }

static const uint8_t ms_os_20[] = {
    U16_TO_U8S_LE(0x000A), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
    U32_TO_U8S_LE(0x06030000), U16_TO_U8S_LE(MS_OS_20_LEN),
    U16_TO_U8S_LE(0x0008), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
    USB_RESET_ITF, 0, U16_TO_U8S_LE(MS_OS_20_LEN - 0x0A),
    U16_TO_U8S_LE(0x0014), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
    'W', 'I', 'N', 'U', 'S', 'B', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    U16_TO_U8S_LE(0x0080), U16_TO_U8S_LE(MS_OS_20_FEATURE_REG_PROPERTY),
    U16_TO_U8S_LE(0x0001), U16_TO_U8S_LE(0x0028),
    'D', 0, 'e', 0, 'v', 0, 'i', 0, 'c', 0, 'e', 0, 'I', 0, 'n', 0, 't', 0, 'e', 0,
    'r', 0, 'f', 0, 'a', 0, 'c', 0, 'e', 0, 'G', 0, 'U', 0, 'I', 0, 'D', 0, 0, 0,
    U16_TO_U8S_LE(0x004E),
    /* {bc7398c1-73cd-4cb7-98b8-913a8fca7bf6}, the SDK's reset GUID */
    '{', 0, 'b', 0, 'c', 0, '7', 0, '3', 0, '9', 0, '8', 0, 'c', 0, '1', 0, '-', 0,
    '7', 0, '3', 0, 'c', 0, 'd', 0, '-', 0, '4', 0, 'c', 0, 'b', 0, '7', 0, '-', 0,
    '9', 0, '8', 0, 'b', 0, '8', 0, '-', 0, '9', 0, '1', 0, '3', 0, 'a', 0, '8', 0,
    'f', 0, 'c', 0, 'a', 0, '7', 0, 'b', 0, 'f', 0, '6', 0, '}', 0, 0, 0,
};
TU_VERIFY_STATIC(sizeof ms_os_20 == MS_OS_20_LEN, "MS OS 2.0 descriptor size");

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *r)
{
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (r->bRequest == USB_MS_VENDOR_CODE && r->wIndex == 7)     /* MS_OS_20_DESCRIPTOR_INDEX */
        return tud_control_xfer(rhport, r, (void *)(uintptr_t)ms_os_20, sizeof ms_os_20);
    return false;
}

static const char *const strs[] = { NULL, "riPod", "riPod", "000001", "Reset" };

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t d[32];
    uint8_t n;
    if (index == 0) {
        d[1] = 0x0409;
        n = 1;
    } else {
        if (index >= sizeof strs / sizeof strs[0]) return NULL;
        const char *s = strs[index];
        n = (uint8_t)strlen(s);
        if (n > 31) n = 31;
        for (uint8_t i = 0; i < n; i++) d[1 + i] = (uint8_t)s[i];
    }
    d[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return d;
}
