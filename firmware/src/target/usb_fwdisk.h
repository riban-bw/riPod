/* The RIPOD-FW drive, USB mass storage LUN 1 (usb_fwdisk.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void     fwdisk_init(void);
uint32_t fwdisk_sectors(void);
void     fwdisk_read(uint32_t lba, uint8_t *buf, uint32_t n);
bool     fwdisk_write(uint32_t lba, const uint8_t *buf, uint32_t n);   /* false: I/O error */
bool     fwdisk_take_ready(void);       /* a checked new image: restart into it */
