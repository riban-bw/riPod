/* microSD in SPI mode (SDSC/SDHC/SDXC) on SPI1, plus the FatFs disk I/O
 * glue. Block-addressed cards (SDHC/SDXC, i.e. any 64 GB card) and byte-
 * addressed SDSC are both handled. */
#include "sd.h"
#include <string.h>
#include "board.h"
#include "diag.h"
#include "ff.h"
#include "diskio.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/time.h"

#define CMD0   0
#define CMD8   8
#define CMD9   9
#define CMD12  12
#define CMD17  17
#define CMD18  18
#define CMD24  24
#define CMD25  25
#define CMD55  55
#define CMD58  58
#define ACMD41 41

static bool     ready;
static bool     block_addr;
static uint32_t sectors;

static inline uint8_t xfer(uint8_t b)
{
    uint8_t r;
    spi_write_read_blocking(SD_SPI, &b, &r, 1);
    return r;
}

static void cs(bool sel)
{
    gpio_put(PIN_SD_CS, !sel);
    xfer(0xFF);                       /* extra clocks around CS changes */
}

static bool wait_ready(uint32_t ms)
{
    absolute_time_t t = make_timeout_time_ms(ms);
    while (xfer(0xFF) != 0xFF)
        if (time_reached(t)) return false;
    return true;
}

static uint8_t send_cmd(uint8_t cmd, uint32_t arg)
{
    if (cmd & 0x80) {                 /* ACMD: prefix CMD55 */
        uint8_t r = send_cmd(CMD55, 0);
        if (r > 1) return r;
        cmd &= 0x7F;
    }
    if (cmd != CMD12) {
        cs(false);
        cs(true);
        if (!wait_ready(500)) return 0xFF;
    }
    uint8_t f[6] = { (uint8_t)(0x40 | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16),
                     (uint8_t)(arg >> 8), (uint8_t)arg, 0x01 };
    if (cmd == CMD0) f[5] = 0x95;
    if (cmd == CMD8) f[5] = 0x87;
    spi_write_blocking(SD_SPI, f, 6);
    if (cmd == CMD12) xfer(0xFF);     /* skip stuff byte */
    uint8_t r;
    int n = 10;
    do { r = xfer(0xFF); } while ((r & 0x80) && --n);
    return r;
}

static bool rx_block(uint8_t *buf, uint32_t len)
{
    absolute_time_t t = make_timeout_time_ms(200);
    uint8_t tok;
    do {
        tok = xfer(0xFF);
        if (time_reached(t)) return false;
    } while (tok == 0xFF);
    if (tok != 0xFE) return false;
    spi_read_blocking(SD_SPI, 0xFF, buf, len);
    xfer(0xFF); xfer(0xFF);           /* CRC */
    return true;
}

static bool tx_block(const uint8_t *buf, uint8_t token)
{
    if (!wait_ready(500)) return false;
    xfer(token);
    if (token == 0xFD) return true;   /* stop tran */
    spi_write_blocking(SD_SPI, buf, 512);
    xfer(0xFF); xfer(0xFF);           /* dummy CRC */
    return (xfer(0xFF) & 0x1F) == 0x05;
}

bool sd_init(void)
{
    spi_init(SD_SPI, SD_SPI_HZ_INIT);
    spi_set_format(SD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_SD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MISO, GPIO_FUNC_SPI);
    gpio_pull_up(PIN_SD_MISO);
    gpio_init(PIN_SD_CS);
    gpio_set_dir(PIN_SD_CS, true);
    gpio_put(PIN_SD_CS, 1);

    ready = false;
    for (int i = 0; i < 10; i++) xfer(0xFF);       /* >= 74 clocks */

    uint8_t ocr[4];
    bool ok = false;
    if (send_cmd(CMD0, 0) == 1) {
        absolute_time_t t = make_timeout_time_ms(1000);
        if (send_cmd(CMD8, 0x1AA) == 1) {            /* SD v2 */
            for (int i = 0; i < 4; i++) ocr[i] = xfer(0xFF);
            if (ocr[2] == 0x01 && ocr[3] == 0xAA) {
                while (!time_reached(t) && send_cmd(0x80 | ACMD41, 1u << 30)) {}
                if (!time_reached(t) && send_cmd(CMD58, 0) == 0) {
                    for (int i = 0; i < 4; i++) ocr[i] = xfer(0xFF);
                    block_addr = (ocr[0] & 0x40) != 0;   /* CCS */
                    ok = true;
                }
            }
        } else {                                     /* SD v1 */
            while (!time_reached(t) && send_cmd(0x80 | ACMD41, 0)) {}
            ok = !time_reached(t) && send_cmd(16, 512) == 0;
            block_addr = false;
        }
    }
    if (ok) {
        uint8_t csd[16];
        ok = send_cmd(CMD9, 0) == 0 && rx_block(csd, 16);
        if (ok) {
            if ((csd[0] >> 6) == 1) {                /* CSD v2 */
                uint32_t c_size = ((uint32_t)(csd[7] & 0x3F) << 16) | (csd[8] << 8) | csd[9];
                sectors = (c_size + 1) << 10;
            } else {                                  /* CSD v1 */
                uint32_t n = (csd[5] & 15) + ((csd[10] & 128) >> 7) + ((csd[9] & 3) << 1) + 2;
                uint32_t c_size = (csd[8] >> 6) + ((uint32_t)csd[7] << 2) + ((uint32_t)(csd[6] & 3) << 10) + 1;
                sectors = c_size << (n - 9);
            }
        }
    }
    cs(false);
    if (ok) spi_set_baudrate(SD_SPI, SD_SPI_HZ);
    ready = ok;
    return ok;
}

bool sd_read(uint32_t lba, uint8_t *buf, uint32_t n)
{
    diag_beat();
    if (!ready) return false;
    uint32_t addr = block_addr ? lba : lba * 512;
    bool ok;
    if (n == 1) {
        ok = send_cmd(CMD17, addr) == 0 && rx_block(buf, 512);
    } else {
        ok = send_cmd(CMD18, addr) == 0;
        for (uint32_t i = 0; ok && i < n; i++) ok = rx_block(buf + 512 * i, 512);
        send_cmd(CMD12, 0);
    }
    cs(false);
    return ok;
}

bool sd_write(uint32_t lba, const uint8_t *buf, uint32_t n)
{
    diag_beat();
    if (!ready) return false;
    uint32_t addr = block_addr ? lba : lba * 512;
    bool ok;
    if (n == 1) {
        ok = send_cmd(CMD24, addr) == 0 && tx_block(buf, 0xFE);
    } else {
        ok = send_cmd(CMD25, addr) == 0;
        for (uint32_t i = 0; ok && i < n; i++) ok = tx_block(buf + 512 * i, 0xFC);
        if (!tx_block(NULL, 0xFD)) ok = false;
    }
    if (!wait_ready(500)) ok = false;
    cs(false);
    return ok;
}

uint32_t sd_sectors(void) { return ready ? sectors : 0; }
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
    case CTRL_SYNC:        cs(true); wait_ready(500); cs(false); return RES_OK;
    case GET_SECTOR_COUNT: *(LBA_t *)buff = sectors; return RES_OK;
    case GET_SECTOR_SIZE:  *(WORD *)buff = 512; return RES_OK;
    case GET_BLOCK_SIZE:   *(DWORD *)buff = 128; return RES_OK;
    }
    return RES_PARERR;
}
