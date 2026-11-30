/* microSD on the ESP32-S3 SDMMC host (4-bit, 40 MHz), plus the FatFs disk
 * I/O glue. ESP-IDF's protocol layer (sdmmc_cmd) handles card
 * initialisation and bounces non-DMA-capable buffers. */
#include "sd.h"
#include "board.h"
#include "diskio.h"
#include "driver/sdmmc_host.h"
#include "ff.h"
#include "sdmmc_cmd.h"

static sdmmc_card_t card;
static bool host_up, ready;

bool sd_init(void)
{
    if (!host_up) {
        if (sdmmc_host_init() != ESP_OK) return false;
        sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
        slot.clk = PIN_SD_CLK;
        slot.cmd = PIN_SD_CMD;
        slot.d0 = PIN_SD_D0;
        slot.d1 = PIN_SD_D1;
        slot.d2 = PIN_SD_D2;
        slot.d3 = PIN_SD_D3;
        slot.width = SD_BUS_WIDTH;
        slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;   /* still fit 10k externals */
        if (sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &slot) != ESP_OK) return false;
        host_up = true;
    }
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_1;
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    ready = sdmmc_card_init(&host, &card) == ESP_OK;
    return ready;
}

bool sd_read(uint32_t lba, uint8_t *buf, uint32_t n)
{
    return ready && sdmmc_read_sectors(&card, buf, lba, n) == ESP_OK;
}

bool sd_write(uint32_t lba, const uint8_t *buf, uint32_t n)
{
    return ready && sdmmc_write_sectors(&card, buf, lba, n) == ESP_OK;
}

uint32_t sd_sectors(void) { return ready ? (uint32_t)card.csd.capacity : 0; }
bool     sd_ready(void)   { return ready; }

/* ---- FatFs diskio ---- */
DSTATUS disk_status(BYTE pdrv)     { return (pdrv == 0 && ready) ? 0 : STA_NOINIT; }
DSTATUS disk_initialize(BYTE pdrv) { return (pdrv == 0 && sd_init()) ? 0 : STA_NOINIT; }

DRESULT disk_read(BYTE pdrv, BYTE *buf, LBA_t sector, UINT count)
{
    if (pdrv) return RES_PARERR;
    return sd_read((uint32_t)sector, buf, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count)
{
    if (pdrv) return RES_PARERR;
    return sd_write((uint32_t)sector, buf, count) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv) return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:        return RES_OK;            /* writes are synchronous */
    case GET_SECTOR_COUNT: *(LBA_t *)buff = sd_sectors(); return RES_OK;
    case GET_SECTOR_SIZE:  *(WORD *)buff = 512; return RES_OK;
    case GET_BLOCK_SIZE:   *(DWORD *)buff = 128; return RES_OK;
    }
    return RES_PARERR;
}
