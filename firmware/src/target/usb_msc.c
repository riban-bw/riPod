/* USB mass storage, two drives (LUNs):
 *   0  "disk mode": the raw microSD. The application unmounts FatFs before
 *      enabling, so the host has exclusive access. Full-speed USB
 *      (~1 MB/s): fine for adding albums; bulk loading 64 GB is faster
 *      with a card reader.
 *   1  RIPOD-FW, always there: copy ripod.uf2 to it to update the
 *      firmware (usb_fwdisk.c). */
#include <string.h>
#include "diag.h"
#include "hal.h"
#include "sd.h"
#include "tusb.h"
#include "usb_fwdisk.h"

#define LUN_CARD 0
#define LUN_FW   1

static volatile bool enabled, ejected, written;

bool usb_host_connected(void) { return tud_mounted(); }
bool usb_disk_ejected(void)   { return ejected; }
bool usb_disk_written(void)   { bool w = written; written = false; return w; }
void usb_task(void)           { diag_beat(); tud_task_ext(0, false); }   /* never block */

void usb_disk_enable(bool on)
{
    if (on) { ejected = false; written = false; }
    enabled = on;
}

uint8_t tud_msc_get_maxlun_cb(void) { return 2; }

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16],
                        uint8_t product_rev[4])
{
    memcpy(vendor_id, "ipodmcro", 8);
    memcpy(product_id, lun == LUN_FW ? "Firmware        " : "Music Player    ", 16);
    memcpy(product_rev, "0.1 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (lun == LUN_FW) return true;
    if (!enabled || ejected || !sd_ready()) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00);   /* no medium */
        return false;
    }
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    if (lun == LUN_FW) { *block_count = fwdisk_sectors(); *block_size = 512; return; }
    *block_count = enabled ? sd_sectors() : 0;
    *block_size = 512;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    (void)power_condition;
    if (lun == LUN_CARD && load_eject && !start) ejected = true;
    return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer,
                          uint32_t bufsize)
{
    if (offset % 512 || bufsize % 512) return -1;
    if (lun == LUN_FW) {
        fwdisk_read(lba + offset / 512, buffer, bufsize / 512);
        return (int32_t)bufsize;
    }
    if (!enabled) return -1;
    return sd_read(lba + offset / 512, buffer, bufsize / 512) ? (int32_t)bufsize : -1;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer,
                           uint32_t bufsize)
{
    if (offset % 512 || bufsize % 512) return -1;
    if (lun == LUN_FW) {
        if (fwdisk_write(lba + offset / 512, buffer, bufsize / 512)) return (int32_t)bufsize;
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0C, 0x00);   /* write error */
        return -1;
    }
    if (!enabled) return -1;
    written = true;
    return sd_write(lba + offset / 512, buffer, bufsize / 512) ? (int32_t)bufsize : -1;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    (void)buffer; (void)bufsize;
    switch (scsi_cmd[0]) {
    case 0x1E:            /* PREVENT ALLOW MEDIUM REMOVAL */
        return 0;
    default:
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
        return -1;
    }
}
