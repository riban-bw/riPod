#include "fwupdate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hal.h"
#include "vfs.h"

#define UF2_MAGIC0     0x0A324655u
#define UF2_MAGIC1     0x9E5D5157u
#define UF2_MAGIC_END  0x0AB16F30u
#define UF2_FLAG_NOT_MAIN 0x00000001u
#define UF2_FLAG_FAMILY   0x00002000u
#define FAMILY_RP2350_ARM_S 0xe48bff59u
#define FLASH_BASE     0x10000000u
#define PAYLOAD        256

/* This firmware's identity, which fwu_check() looks for in an uploaded
 * image: "riPod-fw-id:" and the version. The search key is kept with each
 * byte one higher (and decoded at run time), so the checker's own copy of
 * it doesn't turn up in the image as a false match. */
__attribute__((used)) static const char fw_id[] = "riPod-fw-id:" FW_VERSION;
static const char key_plus1[] = "sjQpe.gx.je;";
#define KEY_LEN 12

const char *fwu_running_version(void) { return fw_id + KEY_LEN; }

static void decode_key(char key[KEY_LEN + 1])
{
    for (int i = 0; i < KEY_LEN; i++) key[i] = (char)(key_plus1[i] - 1);
    key[KEY_LEN] = 0;
}

bool fwu_spare_version(char *out, int n)
{
    char key[KEY_LEN + 1];
    decode_key(key);
    uint32_t cap = fwflash_capacity();
    enum { CHUNK = 4096, OVER = KEY_LEN + 24 };
    char *buf = malloc(CHUNK + OVER);
    bool found = false;
    if (!buf || !cap) { free(buf); return false; }
    /* Overlapping chunks, so a string across a boundary is still found.
     * Only the current image can match first: anything after its end is
     * left over from older, larger images. */
    for (uint32_t off = 0; off < cap && !found; off += CHUNK) {
        uint32_t len = cap - off < CHUNK + OVER ? cap - off : CHUNK + OVER;
        if (!fwflash_read(off, buf, (int)len)) break;
        for (uint32_t k = 0; k + KEY_LEN + 1 < len && k < CHUNK; k++) {
            if (buf[k] != key[0] || memcmp(buf + k, key, KEY_LEN)) continue;
            uint32_t v = k + KEY_LEN;
            int o = 0;
            while (v < len && buf[v] >= ' ' && buf[v] < 127 && o < n - 1) out[o++] = buf[v++];
            out[o] = 0;
            found = o > 0 && v < len && buf[v] == 0;
            if (found) break;
        }
    }
    free(buf);
    return found;
}

static char prev_version[24];
static bool prev_ok;

void fwu_refresh_previous(void)
{
    prev_ok = fwflash_capacity() && fwflash_previous(prev_version, sizeof prev_version) &&
              prev_version[0];
}

const char *fwu_previous(void) { return prev_ok ? prev_version : NULL; }

void fwu_keep_previous(void)
{
    char v[24] = "";
    if (!fwflash_capacity()) return;
    if (!fwu_spare_version(v, sizeof v)) v[0] = 0;   /* not riPod: retired, not offered */
    fwflash_retire(v);
    fwu_refresh_previous();
}

typedef struct {
    uint32_t magic0, magic1, flags, addr, size, block_no, num_blocks, family;
    uint8_t  data[476];
    uint32_t magic_end;
} uf2_t;
_Static_assert(sizeof(uf2_t) == 512, "UF2 block");

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* Reads block i's fields (little-endian on the wire, as on every host). */
static bool read_block(vfs_file *f, uf2_t *b)
{
    uint8_t raw[512];
    if (vfs_read(f, raw, 512) != 512) return false;
    uint32_t *w = &b->magic0;
    for (int k = 0; k < 8; k++) w[k] = le32(raw + 4 * k);
    memcpy(b->data, raw + 32, sizeof b->data);
    b->magic_end = le32(raw + 508);
    return true;
}

static bool ours(const uf2_t *b)
{
    return (b->flags & UF2_FLAG_FAMILY) && b->family == FAMILY_RP2350_ARM_S &&
           !(b->flags & UF2_FLAG_NOT_MAIN);
}

bool fwu_check(const char *path, fwu_info_t *info, const char **why)
{
    memset(info, 0, sizeof *info);
    char key[KEY_LEN + 1];
    decode_key(key);

    vfs_file *f = vfs_open(path, VFS_READ);
    if (!f) { *why = "File missing"; return false; }
    uint32_t size = vfs_size(f), capacity = fwflash_capacity();
    uf2_t *b = malloc(sizeof *b);
    bool ok = false;
    *why = "Not a UF2 file";
    if (!b || !size || size % 512 || size > FWU_MAX) goto out;

    /* The identity string can straddle two blocks: keep the tail of the
     * previous payload in front of the next. */
    char win[KEY_LEN + 24 + PAYLOAD];
    int carry = 0;
    uint32_t next_addr = FLASH_BASE, expect_no = 0, total = 0;
    for (uint32_t i = 0; i < size / 512; i++) {
        if (!read_block(f, b) || b->magic0 != UF2_MAGIC0 || b->magic1 != UF2_MAGIC1 ||
            b->magic_end != UF2_MAGIC_END) { *why = "Not a UF2 file"; goto out; }
        if (!ours(b)) continue;             /* e.g. the RP2350-E10 block */
        if (b->size != PAYLOAD || b->addr % PAYLOAD) { *why = "Unexpected block size"; goto out; }
        if (!info->blocks) { total = b->num_blocks; next_addr = FLASH_BASE; }
        if (b->block_no != expect_no || b->num_blocks != total) { *why = "Blocks missing or out of order"; goto out; }
        expect_no++;
        if (b->addr < next_addr) { *why = "Blocks out of order"; goto out; }
        if (info->blocks == 0 && b->addr != FLASH_BASE) { *why = "Not a flash image"; goto out; }
        if (b->addr + PAYLOAD - FLASH_BASE > (capacity ? capacity : FWU_MAX / 2)) {
            *why = "Too big for the firmware partition";
            goto out;
        }
        next_addr = b->addr + PAYLOAD;
        info->blocks++;
        info->size = next_addr - FLASH_BASE;
        if (!info->version[0]) {
            memcpy(win + carry, b->data, PAYLOAD);
            int n = carry + PAYLOAD;
            for (int k = 0; k + KEY_LEN <= n; k++) {
                if (memcmp(win + k, key, KEY_LEN)) continue;
                int v = k + KEY_LEN, o = 0;
                while (v < n && win[v] && o < (int)sizeof info->version - 1) info->version[o++] = win[v++];
                if (v < n || o == (int)sizeof info->version - 1) { info->version[o] = 0; break; }
                memset(info->version, 0, sizeof info->version);   /* cut off: next block */
                break;
            }
            carry = n < KEY_LEN + 23 ? n : KEY_LEN + 23;
            memmove(win, win + n - carry, (size_t)carry);
        }
    }
    if (!info->blocks) *why = "Not firmware for the RP2350";
    else if (expect_no != total) *why = "Blocks missing";
    else if (!info->version[0]) *why = "Not riPod firmware";
    else if (!capacity) *why = "Load pt.uf2 over USB once first";
    else ok = true;
out:
    free(b);
    vfs_close(f);
    return ok;
}

bool fwu_install(const char *path, const fwu_info_t *info, fwu_progress_fn progress,
                 const char **why)
{
    *why = "Out of memory";
    uint8_t *sec = malloc(FWFLASH_SECTOR);
    uf2_t *b = malloc(sizeof *b);
    vfs_file *f = vfs_open(path, VFS_READ);
    bool ok = false;
    if (!sec || !b || !f) { if (!f) *why = "File missing"; goto out; }
    if (fwflash_capacity() < info->size) { *why = "No spare partition"; goto out; }
    prev_ok = false;                       /* it is about to be overwritten */

    /* Write: gather each 4 KB sector from its blocks (0xFF where the image
     * has gaps), erase it and program it. */
    uint32_t sectors = (info->size + FWFLASH_SECTOR - 1) / FWFLASH_SECTOR, cur = 0;
    memset(sec, 0xFF, FWFLASH_SECTOR);
    *why = "Flash write failed";
    for (uint32_t i = 0, n = vfs_size(f) / 512; i < n; i++) {
        if (!read_block(f, b)) { *why = "Card read failed"; goto out; }
        if (!ours(b)) continue;
        uint32_t off = b->addr - FLASH_BASE, s = off / FWFLASH_SECTOR;
        while (cur < s) {                    /* finish sectors before it */
            if (!fwflash_write(cur * FWFLASH_SECTOR, sec)) goto out;
            memset(sec, 0xFF, FWFLASH_SECTOR);
            if (progress) progress("Writing", ++cur, sectors);
        }
        memcpy(sec + off % FWFLASH_SECTOR, b->data, PAYLOAD);
    }
    if (!fwflash_write(cur * FWFLASH_SECTOR, sec)) goto out;
    if (progress) progress("Writing", sectors, sectors);

    /* Verify: every block against flash. */
    *why = "Verification failed";
    vfs_seek(f, 0);
    uint32_t done = 0;
    for (uint32_t i = 0, n = vfs_size(f) / 512; i < n; i++) {
        if (!read_block(f, b)) { *why = "Card read failed"; goto out; }
        if (!ours(b)) continue;
        uint8_t back[PAYLOAD];
        if (!fwflash_read(b->addr - FLASH_BASE, back, PAYLOAD) || memcmp(back, b->data, PAYLOAD)) goto out;
        if (progress && ++done % 64 == 0) progress("Checking", done, info->blocks);
    }
    ok = true;
out:
    if (f) vfs_close(f);
    free(b);
    free(sec);
    return ok;
}
