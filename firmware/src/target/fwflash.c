/* Firmware updates written by the firmware itself (fwupdate.c), with the
 * RP2350 bootrom's A/B partitions and "try before you buy" (TBYB):
 *
 *   pt.json        two 4 MB partitions, A and B, for the firmware. The rest
 *                  of flash (Bluetooth pairings at the very end) is outside
 *                  them. Loaded once over USB as pt.uf2.
 *   fwflash_*      write a new image into the partition that isn't running,
 *                  read it back, and restart with a "flash update" boot.
 *   TBYB           every image is built flagged TBYB, so the bootrom runs a
 *                  newly written one once, on trial. hal_firmware_confirm()
 *                  buys it once the player is up. If it never gets there,
 *                  the next restart (or the bootrom's watchdog) goes back to
 *                  the old image.
 *
 * The previous firmware is kept, so the user can go back to it. Only one
 * partition may hold a bootable image at a time, or the bootrom would pick
 * between them on its own, so the other image's first sector (where its
 * IMAGE_DEF block is) is "retired": copied to a stash outside the
 * partitions, then erased. Restoring that sector and booting the partition
 * brings the image back exactly as it was (fwflash_restore). The stash
 * also records which partition it belongs to, the image's version, and a
 * CRC of the partition's second sector so it is never put back onto a
 * different image.
 *
 * The bootrom maps the running partition at the start of the XIP window
 * (QMI address translation, ATRANS0). Two other 4 MB windows are set here:
 * ATRANS3 straight onto the top 4 MB of flash, so BTstack's pairing storage
 * reads correctly whichever partition runs, and ATRANS2 onto the spare
 * partition, for checking what was written. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico.h"
#include "boot/picobin.h"
#include "boot/picoboot_constants.h"
#include "boot/uf2.h"
#include "diag.h"
#include "hal.h"
#include "hardware/flash.h"
#include "hardware/structs/qmi.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#include "target.h"

#define WORKAREA   4096
#define WIN_SPARE  2                       /* runtime 0x10800000..          */
#define WIN_TOP    3                       /* runtime 0x10C00000..          */
#define WIN_SIZE   (4u << 20)

static uint32_t spare_start, spare_size;   /* storage offsets, 0 if none   */

/* The stash: a header sector, then the retired first sector. Below
 * BTstack's pairings (the last 12 KB) and the E10 sector, and inside the
 * ATRANS3 window. */
#define STASH_OFF   (PICO_FLASH_SIZE_BYTES - 64 * 1024)
#define STASH_MAGIC 0x52505653u                       /* "SVPR" */
typedef struct {
    uint32_t magic, part_start, sector1_crc, sector0_crc;
    char     version[24];
} stash_t;
#define STASH_RUNTIME(o) ((const uint8_t *)(XIP_NOCACHE_NOALLOC_BASE + WIN_TOP * WIN_SIZE + \
                                            (o) - (PICO_FLASH_SIZE_BYTES - WIN_SIZE)))

static void map_window(int w, uint32_t storage)
{
    qmi_hw->atrans[w] = (uint32_t)((WIN_SIZE >> 12) << QMI_ATRANS0_SIZE_LSB) | (storage >> 12);
    xip_cache_invalidate_all();
}

void fwflash_init(void)
{
    map_window(WIN_TOP, PICO_FLASH_SIZE_BYTES - WIN_SIZE);
}

/* The partition a UF2 for this firmware would go to: the one not running.
 * Fills *start and *size (storage offsets); false without a partition
 * table. */
static bool target_partition(uint32_t *start, uint32_t *size)
{
    uint8_t *work = malloc(WORKAREA);
    if (!work) return false;
    resident_partition_t p;
    int rc = rom_get_uf2_target_partition(work, WORKAREA, RP2350_ARM_S_FAMILY_ID, &p);
    if (rc == BOOTROM_ERROR_PRECONDITION_NOT_MET) {        /* e.g. after a watchdog reboot */
        rom_load_partition_table(work, WORKAREA, false);
        rc = rom_get_uf2_target_partition(work, WORKAREA, RP2350_ARM_S_FAMILY_ID, &p);
    }
    free(work);
    if (rc < 0) return false;
    uint32_t first = (p.permissions_and_location & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS)
                     >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last = (p.permissions_and_location & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS)
                    >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    *start = first * FLASH_SECTOR_SIZE;
    *size = (last + 1 - first) * FLASH_SECTOR_SIZE;
    /* Never the partition we are running from (or no partitions at all,
     * when the whole flash is "the" image at offset 0). */
    intptr_t running = rom_flash_runtime_to_storage_addr(XIP_BASE);
    if (running < 0 || (uint32_t)running == *start || *size > WIN_SIZE) return false;
    return true;
}

uint32_t fwflash_capacity(void)
{
    spare_start = spare_size = 0;
    uint32_t start, size;
    if (!target_partition(&start, &size)) return 0;
    spare_start = start;
    spare_size = size;
    map_window(WIN_SPARE, spare_start);
    return spare_size;
}

typedef struct { uint32_t at; const uint8_t *data; } op_t;

static void do_sector(void *arg)
{
    op_t *op = arg;
    flash_range_erase(op->at, FLASH_SECTOR_SIZE);
    if (op->data) flash_range_program(op->at, op->data, FLASH_SECTOR_SIZE);
}

static bool flash_sector(uint32_t at, const uint8_t *data)
{
    op_t op = { at, data };
    diag_beat();
    return flash_safe_execute(do_sector, &op, 1000) == PICO_OK;
}

bool fwflash_write(uint32_t offset, const uint8_t *sector)
{
    if (!spare_size || offset % FLASH_SECTOR_SIZE || offset + FLASH_SECTOR_SIZE > spare_size) return false;
    /* A new image replaces the retired one: its stash no longer applies. */
    if (offset == 0 && !flash_sector(STASH_OFF, NULL)) return false;
    return flash_sector(spare_start + offset, sector);
}

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); }
    return ~c;
}

static const uint8_t *spare_at(uint32_t offset)
{
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_BASE + WIN_SPARE * WIN_SIZE + offset);
}

static bool erased(const uint8_t *p)
{
    for (int i = 0; i < FLASH_SECTOR_SIZE; i++) if (p[i] != 0xFF) return false;
    return true;
}

bool fwflash_retire(const char *version)
{
    if (!spare_size || erased(spare_at(0))) return false;
    uint8_t *hdr = malloc(FLASH_SECTOR_SIZE), *sec0 = malloc(FLASH_SECTOR_SIZE);
    if (!hdr || !sec0) { free(hdr); free(sec0); return false; }
    memset(hdr, 0xFF, FLASH_SECTOR_SIZE);
    memcpy(sec0, spare_at(0), FLASH_SECTOR_SIZE);  /* can't program from flash */
    stash_t st = { STASH_MAGIC, spare_start, crc32(spare_at(FLASH_SECTOR_SIZE), FLASH_SECTOR_SIZE),
                   crc32(sec0, FLASH_SECTOR_SIZE), "" };
    snprintf(st.version, sizeof st.version, "%s", version);
    memcpy(hdr, &st, sizeof st);
    /* Header last: a stash is only trusted once the sector is in place. */
    bool ok = flash_sector(STASH_OFF, NULL) &&
              flash_sector(STASH_OFF + FLASH_SECTOR_SIZE, sec0) &&
              crc32(STASH_RUNTIME(STASH_OFF + FLASH_SECTOR_SIZE), FLASH_SECTOR_SIZE) == st.sector0_crc &&
              flash_sector(STASH_OFF, hdr) &&
              flash_sector(spare_start, NULL);
    free(hdr);
    free(sec0);
    printf("previous firmware %s retired: %s\n", version, ok ? "ok" : "failed");
    return ok;
}

bool fwflash_previous(char *version, int n)
{
    stash_t st;
    memcpy(&st, STASH_RUNTIME(STASH_OFF), sizeof st);
    if (!spare_size || st.magic != STASH_MAGIC || st.part_start != spare_start ||
        !erased(spare_at(0)) ||
        crc32(spare_at(FLASH_SECTOR_SIZE), FLASH_SECTOR_SIZE) != st.sector1_crc ||
        crc32(STASH_RUNTIME(STASH_OFF + FLASH_SECTOR_SIZE), FLASH_SECTOR_SIZE) != st.sector0_crc)
        return false;
    st.version[sizeof st.version - 1] = 0;
    snprintf(version, (size_t)n, "%s", st.version);
    return true;
}

bool fwflash_restore(void)
{
    char v[24];
    if (!fwflash_previous(v, sizeof v)) return false;
    uint8_t *sec = malloc(FLASH_SECTOR_SIZE);      /* flash can't program from flash */
    if (!sec) return false;
    memcpy(sec, STASH_RUNTIME(STASH_OFF + FLASH_SECTOR_SIZE), FLASH_SECTOR_SIZE);
    uint32_t want = crc32(sec, FLASH_SECTOR_SIZE);
    bool ok = flash_sector(spare_start, sec) && crc32(spare_at(0), FLASH_SECTOR_SIZE) == want;
    free(sec);
    printf("previous firmware %s restored: %s\n", v, ok ? "ok" : "failed");
    return ok;
}

bool fwflash_read(uint32_t offset, void *buf, int len)
{
    if (!spare_size || len < 0 || offset + (uint32_t)len > spare_size) return false;
    /* The uncached alias: just written, so nothing stale in the cache. */
    memcpy(buf, spare_at(offset), (size_t)len);
    return true;
}

void fwflash_boot(void)
{
    if (!spare_size) return;
    hal_audio_amp(false);
    printf("restarting into the new firmware at %08lx\n", (unsigned long)spare_start);
    hal_reboot_prepare();
    rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS,
               100, XIP_BASE + spare_start, 0);
    for (;;) tight_loop_contents();
}

bool hal_firmware_confirm(void)
{
    boot_info_t bi;
    if (rom_get_last_boot_type() != BOOT_TYPE_FLASH_UPDATE || !rom_get_boot_info(&bi))
        return false;                       /* an ordinary start */
    if (!(bi.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING))
        return true;                        /* e.g. back to a previous image */
    uint8_t *work = malloc(WORKAREA);
    if (!work) return false;
    int rc = rom_explicit_buy(work, WORKAREA);
    free(work);
    watchdog_disable();                     /* the trial's watchdog, if any */
    printf("new firmware bought (%d)\n", rc);
    return rc == 0;
}
