/* ST7789V 320x240 IPS TFT over SPI0 with DMA. The bare panel's FPC goes
 * into an FPC-to-DIP adapter board (docs/HARDWARE.md section 5.6). */
#include "config.h"
#include "diag.h"
#include "board.h"
#include "gfx.h"
#include "hal.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "pico/time.h"

#ifndef LCD_MADCTL
#define LCD_MADCTL 0x60     /* MV|MX: landscape, connector on the left.
                               Use 0xA0 to rotate 180 degrees.            */
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 1        /* most IPS panels need INVON                 */
#endif

static int dma_ch = -1;

static void cmd(uint8_t c, const uint8_t *data, int n)
{
    gpio_put(PIN_LCD_CS, 0);
    gpio_put(PIN_LCD_DC, 0);
    spi_write_blocking(LCD_SPI, &c, 1);
    if (n) {
        gpio_put(PIN_LCD_DC, 1);
        spi_write_blocking(LCD_SPI, data, (size_t)n);
    }
    gpio_put(PIN_LCD_CS, 1);
}

static void cmd1(uint8_t c, uint8_t d) { cmd(c, &d, 1); }

void lcd_init(void)
{
    spi_init(LCD_SPI, LCD_SPI_HZ);
    spi_set_format(LCD_SPI, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
    gpio_set_function(PIN_LCD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_LCD_MOSI, GPIO_FUNC_SPI);
    const uint outs[] = { PIN_LCD_CS, PIN_LCD_DC, PIN_LCD_RST };
    for (unsigned i = 0; i < 3; i++) {
        gpio_init(outs[i]);
        gpio_set_dir(outs[i], true);
        gpio_put(outs[i], 1);
    }

    gpio_set_function(PIN_LCD_BL, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(PIN_LCD_BL);
    pwm_set_wrap(slice, 999);
    pwm_set_clkdiv(slice, 6.0f);                 /* ~25 kHz, inaudible */
    pwm_set_gpio_level(PIN_LCD_BL, 0);
    pwm_set_enabled(slice, true);

    gpio_put(PIN_LCD_RST, 0);
    sleep_ms(10);
    gpio_put(PIN_LCD_RST, 1);
    sleep_ms(120);

    cmd(0x01, NULL, 0);  sleep_ms(150);          /* SWRESET */
    cmd(0x11, NULL, 0);  sleep_ms(120);          /* SLPOUT  */
    cmd1(0x3A, 0x55);                            /* COLMOD: 16 bpp */
    cmd1(0x36, LCD_MADCTL);                      /* MADCTL */
    cmd(LCD_INVERT ? 0x21 : 0x20, NULL, 0);      /* INVON / INVOFF */
    cmd(0x13, NULL, 0);                          /* NORON */
    cmd(0x29, NULL, 0);                          /* DISPON */

    dma_ch = dma_claim_unused_channel(true);
}

void lcd_update(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > LCD_H) y1 = LCD_H;
    if (y1 <= y0) return;
    diag_beat();
    uint8_t ca[4] = { 0, 0, (LCD_W - 1) >> 8, (LCD_W - 1) & 0xFF };
    uint8_t ra[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)((y1 - 1) >> 8), (uint8_t)(y1 - 1) };
    cmd(0x2A, ca, 4);
    cmd(0x2B, ra, 4);
    cmd(0x2C, NULL, 0);

    /* Pixel data as 16-bit SPI frames so the RGB565 words go out MSB first. */
    gpio_put(PIN_LCD_CS, 0);
    gpio_put(PIN_LCD_DC, 1);
    spi_set_format(LCD_SPI, 16, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
    dma_channel_config c = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_dreq(&c, spi_get_dreq(LCD_SPI, true));
    dma_channel_configure(dma_ch, &c, &spi_get_hw(LCD_SPI)->dr, &gfx_fb[y0][0],
                          (uint)((y1 - y0) * LCD_W), true);
    dma_channel_wait_for_finish_blocking(dma_ch);
    while (spi_is_busy(LCD_SPI)) tight_loop_contents();
    spi_set_format(LCD_SPI, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
    gpio_put(PIN_LCD_CS, 1);
}

void lcd_backlight(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pwm_set_gpio_level(PIN_LCD_BL, (uint16_t)(pct * pct / 10));  /* ~gamma 2 */
}

void lcd_sleep(bool s)
{
    cmd(s ? 0x28 : 0x29, NULL, 0);    /* DISPOFF / DISPON */
    cmd(s ? 0x10 : 0x11, NULL, 0);    /* SLPIN / SLPOUT */
    sleep_ms(120);
}
