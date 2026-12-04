/* Pin assignment for the Pimoroni Pico LiPo 2 XL W (PIM776: RP2350B, RM2
 * radio, 16 MB flash, 8 MB PSRAM, MCP73831 LiPo charger). Matches
 * docs/HARDWARE.md section 4.
 *
 * Used inside the board and not available here:
 *   GP23, GP24, GP25, GP29  RM2 radio (WL_ON, data, CS, clock)
 *   GP30                    BOOT/USER button (wakes into the bootloader)
 *   GP43                    battery sense, VBAT / 3 (1M5 / 750k)
 *   GP47                    PSRAM chip select (PSRAM unused)
 *   WL_GPIO0 / WL_GPIO2     user LED / VBUS sense, read through the radio
 * The charger's STAT output only drives the red LED; it is not readable. */
#pragma once

/* Debug UART (header pins 1-2) */
#define PIN_UART_TX     0
#define PIN_UART_RX     1

/* ST7789V TFT on SPI0, through its FPC adapter board */
#define LCD_SPI         spi0
#define PIN_LCD_SCK     2       /* SPI0 SCK                                  */
#define PIN_LCD_MOSI    3       /* SPI0 TX                                   */
#define PIN_LCD_DC      6
#define PIN_LCD_CS      7
#define PIN_LCD_RST     8
#define PIN_LCD_BL      9       /* PWM 4B -> backlight N-MOSFET gate         */
#define LCD_SPI_HZ      62500000

/* TLV320DAC3100 control on I2C0 (also the board's Qw/ST connector) */
#define CODEC_I2C       i2c0
#define PIN_I2C_SDA     4
#define PIN_I2C_SCL     5
#define CODEC_I2C_HZ    400000

/* Click wheel: DATA and CLK must be consecutive (PIO `wait pin`).
 * CLK is also the wake-up source from deep sleep. */
#define PIN_WHEEL_DATA  10
#define PIN_WHEEL_CLK   11

/* microSD on SPI1, through its breakout board */
#define SD_SPI          spi1
#define PIN_SD_MISO     12      /* SPI1 RX                                   */
#define PIN_SD_CS       13
#define PIN_SD_SCK      14      /* SPI1 SCK                                  */
#define PIN_SD_MOSI     15      /* SPI1 TX                                   */
#define SD_SPI_HZ_INIT  400000
#define SD_SPI_HZ       25000000

/* Status / misc */
#define PIN_HOLD        16      /* hold switch to GND, internal pull-up      */
#define HOLD_ACTIVE_LOW 1
#define PIN_PIEZO       17      /* PWM 0B -> piezo via NPN                   */

/* I2S to the TLV320DAC3100: BCLK and LRCK must be consecutive (PIO
 * side-set). The codec's PLL runs from BCLK, so MCLK is not used. */
#define PIN_I2S_DIN     18
#define PIN_I2S_BCLK    19
#define PIN_I2S_LRCK    20
#define PIN_CODEC_RST   21      /* TLV320DAC3100 RST, active low             */

/* Peripheral power: P-MOSFET high-side switch that feeds the display
 * logic, the microSD card and the DAC from 3V3. Low = on. A 100k pull-up
 * on the gate keeps it off while the RP2350 sleeps. */
#define PIN_PERIPH_EN_N 22

/* Battery sense (on the board): GP43 = ADC3 on the RP2350B */
#define PIN_VBAT_SENSE  43
#define VBAT_ADC_INPUT  (PIN_VBAT_SENSE - 40)
#define VBAT_DIVIDER    3

/* Charger status: the MCP73831's STAT pin (at the board's red charge LED)
 * through a 12k / 20k divider (STAT rises to VBUS when charging ends). Low while charging, high when charged;
 * low without USB. Build with CHG_STAT_WIRED=0 if it isn't wired, and
 * charging is then guessed from the battery voltage. */
#define PIN_CHG_STAT    26
#ifndef CHG_STAT_WIRED
#define CHG_STAT_WIRED  1
#endif

/* MAX17048 fuel gauge on its own bus, I2C1, owned by core 0. Its pull-ups
 * go to the always-on 3V3 so it keeps tracking while the player sleeps
 * (the DAC's I2C0 pull-ups lose power then). */
#define GAUGE_I2C       i2c1
#define PIN_GAUGE_SDA   34
#define PIN_GAUGE_SCL   35
#define GAUGE_I2C_HZ    100000

/* Spare on the headers: GP27, GP28, GP31-33, GP36-39, GP44-46.
 * Suggested: GP27 for the headphone jack's detect switch (not used yet). */

/* PIO allocation. The CYW43 driver claims a free state machine on any PIO
 * (bt_init() runs first); the wheel gets PIO2 to itself. */
#define AUDIO_PIO       pio0
#define WHEEL_PIO       pio2
