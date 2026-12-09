/* picotool's reset interface: a vendor-specific USB interface (class 0xFF,
 * subclass 0, protocol 1) that `picotool reboot` and `picotool load -f`
 * use to restart the player into its USB bootloader, or back into the
 * firmware, without touching it. This is the protocol of the SDK's
 * pico_stdio_usb reset interface, which riPod doesn't link because it
 * has its own USB descriptors (disk mode only).
 *
 * Our VID/PID isn't Raspberry Pi's, so picotool needs
 *   --vid 0x1209 --pid 0x0001
 * to look at the device at all (docs/FIRMWARE.md).
 *
 * The request is only recorded here. The app picks it up with
 * usb_reboot_request(), saves its state and restarts (app.c). Requests
 * come from tud_task(), so this all runs on core 0. */
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "hal.h"
#include "usb_fwdisk.h"
#include "usb_reset.h"

#define RESET_REQUEST_BOOTSEL 0x01
#define RESET_REQUEST_FLASH   0x02

static uint8_t           itf_num = 0xFF;
static volatile int      request;           /* USB_REBOOT_* */
static volatile uint32_t disable_mask;

int usb_reboot_request(void)
{
    int r = request;
    request = USB_REBOOT_NONE;
    if (r == USB_REBOOT_NONE && fwdisk_take_ready()) r = USB_REBOOT_NEW_FIRMWARE;
    return r;
}

uint32_t usb_reset_disable_mask(void) { return disable_mask; }

static void resetd_init(void) {}
static void resetd_reset(uint8_t rhport) { (void)rhport; itf_num = 0xFF; }

static uint16_t resetd_open(uint8_t rhport, tusb_desc_interface_t const *d, uint16_t max_len)
{
    (void)rhport;
    TU_VERIFY(d->bInterfaceClass == TUSB_CLASS_VENDOR_SPECIFIC &&
              d->bInterfaceSubClass == USB_RESET_SUBCLASS &&
              d->bInterfaceProtocol == USB_RESET_PROTOCOL, 0);
    TU_VERIFY(max_len >= sizeof(tusb_desc_interface_t), 0);
    itf_num = d->bInterfaceNumber;
    return sizeof(tusb_desc_interface_t);
}

static bool resetd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *r)
{
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (r->wIndex != itf_num) return false;
    if (r->bRequest == RESET_REQUEST_BOOTSEL) {
        /* Low bits: bootloader interfaces to disable (picotool -f asks to
         * hide the drive). The activity-LED bits are ignored. */
        disable_mask = r->wValue & 0x7F;
        request = USB_REBOOT_BOOTLOADER;
    } else if (r->bRequest == RESET_REQUEST_FLASH) {
        request = USB_REBOOT_FIRMWARE;
    } else {
        return false;
    }
    return tud_control_status(rhport, r);       /* ack before we disappear */
}

static bool resetd_xfer_cb(uint8_t rhport, uint8_t ep, xfer_result_t res, uint32_t n)
{
    (void)rhport; (void)ep; (void)res; (void)n;
    return true;
}

static const usbd_class_driver_t resetd = {
#if CFG_TUSB_DEBUG >= 2
    .name            = "RESET",
#endif
    .init            = resetd_init,
    .reset           = resetd_reset,
    .open            = resetd_open,
    .control_xfer_cb = resetd_control_xfer_cb,
    .xfer_cb         = resetd_xfer_cb,
    .sof             = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *count)
{
    *count = 1;
    return &resetd;
}
