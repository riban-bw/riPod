/* Firmware updates over Wi-Fi: Wi-Fi Sync's page sends ripod.uf2, which is
 * kept on the card, checked, and on the user's say-so written into the
 * spare flash partition (hal.h fwflash_*), read back, and booted on trial.
 * See docs/FIRMWARE.md, "Updating the firmware". UI context. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "config.h"

#define FWU_FILE    LIB_DIR "/update.uf2"     /* received, waiting          */
#define FWU_TMP     LIB_DIR "/update.tmp"     /* still arriving             */
#define FWU_MARK    LIB_DIR "/update.txt"     /* "update <version>" or "switch
                                                 <version>": for the message
                                                 after the restart          */
#define FWU_MAX     (8u * 1024 * 1024)        /* UF2 size limit (2x image)  */

typedef struct {
    uint32_t size;          /* image bytes, from the first block's address  */
    uint32_t blocks;        /* rp2350-arm-s blocks                           */
    char     version[24];   /* from the image's identity string             */
} fwu_info_t;

typedef void (*fwu_progress_fn)(const char *phase, uint32_t done, uint32_t total);

const char *fwu_running_version(void);
/* Checks a UF2 thoroughly: block framing, family, addresses in order and
 * within the partition, and that it is riPod firmware. *why explains a no. */
bool fwu_check(const char *path, fwu_info_t *info, const char **why);
/* The firmware in the spare partition: its identity string's version, or
 * false if there's none. Scans the partition (fwflash_capacity() first). */
bool fwu_spare_version(char *out, int n);
/* After an update or switch has started and confirmed itself: retire the
 * firmware it replaced, so it is kept and the user can go back to it. */
void fwu_keep_previous(void);
/* The previous firmware's version if it can be switched back to, or NULL.
 * Cached; fwu_keep_previous() and fwu_forget_previous() update it.        */
const char *fwu_previous(void);
void fwu_refresh_previous(void);
/* Writes and verifies the image; the caller then calls fwflash_boot().
 * It replaces the previous firmware; the running one becomes previous. */
bool fwu_install(const char *path, const fwu_info_t *info, fwu_progress_fn progress,
                 const char **why);
