/* FatFs disk I/O backed by a host image file (simulator / mkimage). */
#include <stdio.h>
#include "ff.h"
#include "diskio.h"

const char *image_path;
static FILE *img;
static LBA_t nsec;

DSTATUS disk_status(BYTE pdrv) { return (pdrv == 0 && img) ? 0 : STA_NOINIT; }

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv) return STA_NOINIT;
    if (!img && !(img = fopen(image_path, "r+b"))) return STA_NOINIT;
    fseek(img, 0, SEEK_END);
    nsec = (LBA_t)(ftell(img) / 512);
    return 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buf, LBA_t s, UINT n)
{
    if (pdrv || !img) return RES_NOTRDY;
    fseek(img, (long)s * 512, SEEK_SET);
    return fread(buf, 512, n, img) == n ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buf, LBA_t s, UINT n)
{
    if (pdrv || !img) return RES_NOTRDY;
    fseek(img, (long)s * 512, SEEK_SET);
    return fwrite(buf, 512, n, img) == n ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv) return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:        fflush(img); return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t *)buff = nsec; return RES_OK;
    case GET_SECTOR_SIZE:  *(WORD *)buff = 512; return RES_OK;
    case GET_BLOCK_SIZE:   *(DWORD *)buff = 1; return RES_OK;
    }
    return RES_PARERR;
}
