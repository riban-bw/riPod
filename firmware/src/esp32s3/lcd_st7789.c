/* ST7789V 320x240 IPS TFT over SPI2 with DMA. Rows are byte-swapped into
 * two small DMA bounce buffers (the panel wants RGB565 big-endian), so the
 * next chunk is prepared while the previous one is on the wire. */
#include "config.h"
#if defined(DISPLAY_ST7789)
#include <assert.h>
#include "board.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "hal.h"

#ifndef LCD_MADCTL
#define LCD_MADCTL 0x60     /* MV|MX: landscape, connector on the left.
                               Use 0xA0 to rotate 180 degrees.            */
#endif
#ifndef LCD_INVERT
#define LCD_INVERT 1        /* most IPS panels need INVON                 */
#endif

#define CHUNK_ROWS 16
#define CHUNK_PX   (CHUNK_ROWS * LCD_W)
#define BL_TIMER   LEDC_TIMER_0
#define BL_CHANNEL LEDC_CHANNEL_0

static spi_device_handle_t dev;
static uint16_t *bounce[2];

static void cmd(uint8_t c, const uint8_t *data, int n)
{
    spi_transaction_t t = { .length = 8, .tx_buffer = &c };
    gpio_set_level(PIN_LCD_DC, 0);
    spi_device_polling_transmit(dev, &t);
    if (n) {
        spi_transaction_t d = { .length = (size_t)n * 8, .tx_buffer = data };
        gpio_set_level(PIN_LCD_DC, 1);
        spi_device_polling_transmit(dev, &d);
    }
}

static void cmd1(uint8_t c, uint8_t d) { cmd(c, &d, 1); }
static void sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

void lcd_init(void)
{
    spi_bus_config_t bus = {
        .mosi_io_num = PIN_LCD_MOSI, .miso_io_num = -1, .sclk_io_num = PIN_LCD_SCK,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = CHUNK_PX * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO));
    spi_device_interface_config_t di = {
        .mode = 3,                        /* CPOL 1, CPHA 1 */
        .clock_speed_hz = LCD_SPI_HZ,
        .spics_io_num = PIN_LCD_CS,
        .queue_size = 2,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(LCD_SPI_HOST, &di, &dev));
    for (int i = 0; i < 2; i++) {
        bounce[i] = heap_caps_malloc(CHUNK_PX * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        assert(bounce[i]);
    }

    gpio_reset_pin(PIN_LCD_DC);
    gpio_set_direction(PIN_LCD_DC, GPIO_MODE_OUTPUT);
    gpio_reset_pin(PIN_LCD_RST);
    gpio_set_direction(PIN_LCD_RST, GPIO_MODE_OUTPUT);

    ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
                              .timer_num = BL_TIMER, .freq_hz = 25000, .clk_cfg = LEDC_AUTO_CLK };
    ESP_ERROR_CHECK(ledc_timer_config(&t));          /* ~25 kHz, inaudible */
    ledc_channel_config_t c = { .gpio_num = PIN_LCD_BL, .speed_mode = LEDC_LOW_SPEED_MODE,
                                .channel = BL_CHANNEL, .timer_sel = BL_TIMER, .duty = 0 };
    ESP_ERROR_CHECK(ledc_channel_config(&c));

    gpio_set_level(PIN_LCD_RST, 0);
    sleep_ms(10);
    gpio_set_level(PIN_LCD_RST, 1);
    sleep_ms(120);

    cmd(0x01, NULL, 0);  sleep_ms(150);          /* SWRESET */
    cmd(0x11, NULL, 0);  sleep_ms(120);          /* SLPOUT  */
    cmd1(0x3A, 0x55);                            /* COLMOD: 16 bpp */
    cmd1(0x36, LCD_MADCTL);                      /* MADCTL */
    cmd(LCD_INVERT ? 0x21 : 0x20, NULL, 0);      /* INVON / INVOFF */
    cmd(0x13, NULL, 0);                          /* NORON */
    cmd(0x29, NULL, 0);                          /* DISPON */
}

void lcd_update(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > LCD_H) y1 = LCD_H;
    if (y1 <= y0) return;
    uint8_t ca[4] = { 0, 0, (LCD_W - 1) >> 8, (LCD_W - 1) & 0xFF };
    uint8_t ra[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)((y1 - 1) >> 8), (uint8_t)(y1 - 1) };
    cmd(0x2A, ca, 4);
    cmd(0x2B, ra, 4);
    cmd(0x2C, NULL, 0);

    gpio_set_level(PIN_LCD_DC, 1);
    static spi_transaction_t tr[2];
    spi_transaction_t *done;
    int inflight = 0, k = 0;
    for (int y = y0; y < y1; y += CHUNK_ROWS, k ^= 1) {
        int rows = y1 - y < CHUNK_ROWS ? y1 - y : CHUNK_ROWS;
        if (inflight == 2) {                     /* wait until bounce[k] is free */
            spi_device_get_trans_result(dev, &done, portMAX_DELAY);
            inflight--;
        }
        const uint16_t *src = &gfx_fb[y][0];
        uint16_t *dst = bounce[k];
        for (int i = 0; i < rows * LCD_W; i++) dst[i] = (uint16_t)(src[i] << 8 | src[i] >> 8);
        tr[k] = (spi_transaction_t){ .length = (size_t)rows * LCD_W * 16, .tx_buffer = dst };
        spi_device_queue_trans(dev, &tr[k], portMAX_DELAY);
        inflight++;
    }
    while (inflight--) spi_device_get_trans_result(dev, &done, portMAX_DELAY);
}

void lcd_backlight(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL, (uint32_t)(pct * pct * 1023 / 10000));  /* ~gamma 2 */
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BL_CHANNEL);
}

void lcd_contrast(int pct) { (void)pct; }

void lcd_sleep(bool s)
{
    cmd(s ? 0x28 : 0x29, NULL, 0);    /* DISPOFF / DISPON */
    cmd(s ? 0x10 : 0x11, NULL, 0);    /* SLPIN / SLPOUT */
    sleep_ms(120);
}
#endif
