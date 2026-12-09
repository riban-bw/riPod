/* The RIPOD-FW drive: USB mass storage LUN 1, always present next to the
 * card (LUN 0, usb_msc.c). It works like the RP2350 bootloader's drive, but
 * while the player runs: copy ripod.uf2 onto it and the player writes the
 * image into the spare flash partition (fwflash.c), checks it, and
 * restarts into it on trial. If the new firmware doesn't start properly,
 * the bootrom goes back to the old one.
 *
 * There is no storage behind the drive. Reads are made up on the spot: a
 * 16 MB FAT16 volume holding INFO_UF2.TXT and LOG.TXT (diag.c). Writes are
 * looked at one 512-byte sector at a time: UF2 blocks for the RP2350 (Arm,
 * secure) are taken, everything else (the host's FAT and directory
 * updates, other families) is ignored, as the bootrom does. Blocks may come
 * in any order; a 4 KB flash sector is gathered in RAM and written when a
 * block for another sector arrives, read back first if it was written
 * already. A pause of more than SESSION_GAP_MS between blocks starts over,
 * so a copy that was cut off can't mix with the next one. The whole image
 * must be riPod firmware (fwupdate.c's identity
 * check), or its first sector is erased again, so it can't boot.
 *
 * Needs the partition table (pt.uf2): without it there is no spare
 * partition, and a copy fails with an I/O error. All of this runs in
 * tud_task(), on core 0 in the UI loop, where fwflash_* may be called. */
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "diag.h"
#include "fwupdate.h"
#include "hal.h"
#include "usb_fwdisk.h"

/* ---- the volume ---- */

#define SECTORS      32768u                     /* 16 MB: room for any UF2  */
#define SPC          4u                         /* 2 KB clusters            */
#define FAT_SECS     32u
#define FAT1         1u
#define FAT2         (FAT1 + FAT_SECS)
#define ROOT         (FAT2 + FAT_SECS)
#define ROOT_ENTRIES 512u
#define DATA         (ROOT + ROOT_ENTRIES * 32 / 512)
#define CLUSTER(c)   (DATA + ((c) - 2) * SPC)

#define INFO_CLUSTER 2u                         /* one cluster              */
#define LOG_CLUSTER  3u                         /* LOG_CLUSTERS clusters    */
#define LOG_CLUSTERS 4u                         /* = diag.c's 8 KB ring     */

static char        info[1024];
static const char *status = "Ready";

static void make_info(void)
{
    snprintf(info, sizeof info,
             "UF2 Bootloader v1.0 compatible (riPod firmware drive)\r\n"
             "Model: " FW_NAME "\r\n"
             "Board-ID: RP2350-" FW_NAME "\r\n"
             "Firmware: %s\r\n"
             "Status: %s\r\n"
             "\r\n"
             "Copy ripod.uf2 here to update the firmware. The player restarts\r\n"
             "into it on trial; if it doesn't start properly, the firmware\r\n"
             "running now comes back.\r\n"
             "\r\n"
             "LOG.TXT is the firmware's log, kept across restarts (not power\r\n"
             "cuts). Eject and reconnect to see newer lines.\r\n",
             fwu_running_version(), status);
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static void boot_sector(uint8_t *s)
{
    static const uint8_t jmp[3] = { 0xEB, 0x3C, 0x90 };
    memcpy(s, jmp, 3);
    memcpy(s + 3, "MSWIN4.1", 8);
    put16(s + 11, 512);
    s[13] = SPC;
    put16(s + 14, FAT1);                        /* reserved sectors         */
    s[16] = 2;                                  /* FATs                     */
    put16(s + 17, ROOT_ENTRIES);
    put16(s + 19, SECTORS);
    s[21] = 0xF8;                               /* fixed disk               */
    put16(s + 22, FAT_SECS);
    put16(s + 24, 1);                           /* sectors per track        */
    put16(s + 26, 1);                           /* heads                    */
    s[36] = 0x80;                               /* drive number             */
    s[38] = 0x29;                               /* extended boot signature  */
    put32(s + 39, 0x52504657);                  /* volume ID                */
    memcpy(s + 43, "RIPOD-FW   ", 11);
    memcpy(s + 54, "FAT16   ", 8);
    s[510] = 0x55;
    s[511] = 0xAA;
}

/* FAT16 entry n of the files' chains; 0 (free) past them. */
static uint16_t fat_entry(uint32_t n)
{
    if (n == 0) return 0xFFF8;
    if (n == 1 || n == INFO_CLUSTER) return 0xFFFF;
    if (n >= LOG_CLUSTER && n < LOG_CLUSTER + LOG_CLUSTERS)
        return n + 1 < LOG_CLUSTER + LOG_CLUSTERS ? (uint16_t)(n + 1) : 0xFFFF;
    return 0;
}

static void dir_entry(uint8_t *e, const char name[11], uint8_t attr, uint32_t cluster,
                      uint32_t size)
{
    memcpy(e, name, 11);
    e[11] = attr;
    put16(e + 22, 0);                           /* 00:00                    */
    put16(e + 24, (46u << 9) | (12u << 5) | 8u);    /* 2026-12-08           */
    put16(e + 16, (46u << 9) | (12u << 5) | 8u);
    put16(e + 18, (46u << 9) | (12u << 5) | 8u);
    put16(e + 26, cluster);
    put32(e + 28, size);
}

static void read_sector(uint32_t lba, uint8_t *s)
{
    memset(s, 0, 512);
    if (lba == 0) {
        boot_sector(s);
    } else if (lba >= FAT1 && lba < ROOT) {
        uint32_t first = ((lba - FAT1) % FAT_SECS) * 256;     /* both FATs alike */
        for (uint32_t i = 0; i < 256; i++) put16(s + 2 * i, fat_entry(first + i));
    } else if (lba == ROOT) {
        uint32_t log = diag_log_size();
        dir_entry(s, "RIPOD-FW   ", 0x08, 0, 0);              /* volume label */
        dir_entry(s + 32, "INFO_UF2TXT", 0x01, INFO_CLUSTER, (uint32_t)strlen(info));
        dir_entry(s + 64, "LOG     TXT", 0x01, LOG_CLUSTER, log);
    } else if (lba >= CLUSTER(INFO_CLUSTER) && lba < CLUSTER(INFO_CLUSTER + 1)) {
        uint32_t off = (lba - CLUSTER(INFO_CLUSTER)) * 512, len = (uint32_t)strlen(info);
        if (off < len) memcpy(s, info + off, len - off < 512 ? len - off : 512);
    } else if (lba >= CLUSTER(LOG_CLUSTER) && lba < CLUSTER(LOG_CLUSTER + LOG_CLUSTERS)) {
        diag_log_read((lba - CLUSTER(LOG_CLUSTER)) * 512, (char *)s, 512);
    }
}

/* ---- receiving a UF2 ---- */

#define UF2_MAGIC0        0x0A324655u
#define UF2_MAGIC1        0x9E5D5157u
#define UF2_MAGIC_END     0x0AB16F30u
#define UF2_FLAG_NOT_MAIN 0x00000001u
#define UF2_FLAG_FAMILY   0x00002000u
#define FAMILY_RP2350_ARM_S 0xe48bff59u
#define FLASH_BASE        0x10000000u
#define PAYLOAD           256u
#define MAX_BLOCKS        (4u * 1024 * 1024 / PAYLOAD)       /* a 4 MB partition */
#define MAX_SECTORS       (4u * 1024 * 1024 / FWFLASH_SECTOR)
#define SESSION_GAP_MS    3000u

static struct {
    bool     active;                  /* blocks of one image arriving       */
    uint32_t total, got, capacity, last_ms;
    int32_t  cur;                     /* flash sector held in sec[], or -1  */
} rx;
static uint8_t sec[FWFLASH_SECTOR];
static uint8_t got_map[MAX_BLOCKS / 8];
static uint8_t written_map[MAX_SECTORS / 8];
static bool     ready;                /* complete and checked: restart     */
static uint32_t last_write_ms;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static bool bit(const uint8_t *m, uint32_t i) { return m[i / 8] & (1u << (i % 8)); }
static void set_bit(uint8_t *m, uint32_t i) { m[i / 8] |= (uint8_t)(1u << (i % 8)); }

static void fail(const char *why)
{
    printf("fwdisk: %s\n", why);
    status = why;
    make_info();
    rx.active = false;
}

static bool flush(void)
{
    if (rx.cur < 0) return true;
    uint32_t at = (uint32_t)rx.cur * FWFLASH_SECTOR;
    rx.cur = -1;
    if (!fwflash_write(at, sec)) return false;
    set_bit(written_map, at / FWFLASH_SECTOR);
    uint8_t back[PAYLOAD];
    for (uint32_t o = 0; o < FWFLASH_SECTOR; o += PAYLOAD)
        if (!fwflash_read(at + o, back, PAYLOAD) || memcmp(back, sec + o, PAYLOAD)) return false;
    return true;
}

static void finish(void)
{
    if (!flush()) { fail("Flash write failed"); return; }
    rx.active = false;
    char v[24];
    if (!fwu_spare_version(v, sizeof v)) {
        memset(sec, 0xFF, sizeof sec);         /* not ours: make it unbootable */
        fwflash_write(0, sec);
        fail("Not riPod firmware");
        return;
    }
    printf("fwdisk: riPod %s received, restarting into it\n", v);
    status = "Received, restarting into it";
    make_info();
    ready = true;
}

/* One 512-byte sector the host wrote. False: a UF2 for us that can't be
 * taken (the copy then fails on the host). */
static bool take(const uint8_t *s)
{
    if (le32(s) != UF2_MAGIC0 || le32(s + 4) != UF2_MAGIC1 || le32(s + 508) != UF2_MAGIC_END)
        return true;                            /* not a UF2 block          */
    uint32_t flags = le32(s + 8), addr = le32(s + 12), size = le32(s + 16),
             no = le32(s + 20), total = le32(s + 24), family = le32(s + 28);
    if (!(flags & UF2_FLAG_FAMILY) || family != FAMILY_RP2350_ARM_S || (flags & UF2_FLAG_NOT_MAIN))
        return true;                            /* e.g. the RP2350-E10 block */

    uint32_t now = hal_millis();
    bool gap = now - rx.last_ms > SESSION_GAP_MS;
    rx.last_ms = now;
    if (!rx.active || total != rx.total || gap) {   /* a new image */
        ready = false;
        rx.capacity = fwflash_capacity();
        if (!rx.capacity) { fail("No partition table: load pt.uf2 once (docs/FIRMWARE.md)"); return false; }
        if (!total || total > MAX_BLOCKS) { fail("Not a firmware image"); return false; }
        memset(got_map, 0, sizeof got_map);
        memset(written_map, 0, sizeof written_map);
        rx.active = true;
        rx.total = total;
        rx.got = 0;
        rx.cur = -1;
        status = "Receiving";
        make_info();
        printf("fwdisk: receiving %lu blocks\n", (unsigned long)total);
    }
    if (size != PAYLOAD || addr % PAYLOAD || addr < FLASH_BASE || no >= total ||
        addr - FLASH_BASE + PAYLOAD > rx.capacity) {
        fail("Too big or not a flash image");
        return false;
    }
    if (bit(got_map, no)) return true;          /* written again            */

    uint32_t off = addr - FLASH_BASE, s_no = off / FWFLASH_SECTOR;
    if ((int32_t)s_no != rx.cur) {
        if (!flush()) { fail("Flash write failed"); return false; }
        if (bit(written_map, s_no)) fwflash_read(s_no * FWFLASH_SECTOR, sec, FWFLASH_SECTOR);
        else memset(sec, 0xFF, sizeof sec);
        rx.cur = (int32_t)s_no;
    }
    memcpy(sec + off % FWFLASH_SECTOR, s + 32, PAYLOAD);
    set_bit(got_map, no);
    if (++rx.got == rx.total) finish();
    return rx.active || ready;
}

/* ---- usb_msc.c's LUN 1 ---- */

void fwdisk_init(void) { make_info(); }
uint32_t fwdisk_sectors(void) { return SECTORS; }

void fwdisk_read(uint32_t lba, uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) read_sector(lba + i, buf + 512 * i);
}

bool fwdisk_write(uint32_t lba, const uint8_t *buf, uint32_t n)
{
    (void)lba;
    last_write_ms = hal_millis();
    for (uint32_t i = 0; i < n; i++)
        if (!take(buf + 512 * i)) return false;
    return true;
}

/* A checked image, and the host has stopped writing for a second (its
 * directory updates come after the data). Then once only. */
bool fwdisk_take_ready(void)
{
    if (!ready || hal_millis() - last_write_ms < 1000) return false;
    ready = false;
    return true;
}
