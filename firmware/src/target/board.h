/* RP2350A pin assignment. Matches docs/HARDWARE.md section 4.
 * All pins are also usable on a Raspberry Pi Pico 2 for bench bring-up
 * (GP23/24/25/29 are reserved on that board and are not used here, except
 * GP24 which is the Pico 2's own VBUS sense and is used for that purpose).
 *
 * BLUETOOTH builds (Pico 2 W, or a custom board with a CYW43439 / RM2
 * module): GP23, GP24, GP25 and GP29 belong to the radio's SPI bus, so VBUS
 * sense moves to GP16 and the original LCD is not available. */
#pragma once

#ifndef BLUETOOTH
#define BLUETOOTH 0
#endif
#if BLUETOOTH && defined(DISPLAY_HD66753)
#error "The Bluetooth build needs GP23/25/29, which the original LCD uses"
#endif

/* Debug UART (test pads) */
#define PIN_UART_TX     0
#define PIN_UART_RX     1

/* ST7789 TFT on SPI0 */
#define LCD_SPI         spi0
#define PIN_LCD_SCK     2
#define PIN_LCD_MOSI    3
#define PIN_LCD_DC      4
#define PIN_LCD_CS      5
#define PIN_LCD_RST     6
#define PIN_LCD_BL      7       /* PWM 3B -> backlight LED driver EN/PWM   */
#define LCD_SPI_HZ      62500000

/* Original iPod LCD (HD66753-compatible, 8080 8-bit bus), DISPLAY_HD66753.
 * Data pins need not be contiguous: a lookup table maps byte -> GPIO mask. */
#define PIN_HD_D0       2
#define PIN_HD_D1       3
#define PIN_HD_D2       4
#define PIN_HD_D3       5
#define PIN_HD_D4       6
#define PIN_HD_D5       21
#define PIN_HD_D6       23
#define PIN_HD_D7       25
#define PIN_HD_RS       29
#define PIN_HD_WR       16
/* CS tied low, RD tied high, RESET via RC on the adapter board. */

/* Click wheel: DATA and CLK must be consecutive (PIO `wait pin`). */
#define PIN_WHEEL_DATA  8
#define PIN_WHEEL_CLK   9

/* microSD on SPI1 */
#define SD_SPI          spi1
#define PIN_SD_SCK      10
#define PIN_SD_MOSI     11
#define PIN_SD_MISO     12
#define PIN_SD_CS       13
#define SD_SPI_HZ_INIT  400000
#define SD_SPI_HZ       25000000

/* Status / misc */
#define PIN_CHG_N       14      /* charger STAT, open drain, low = charging */
#define PIN_HOLD        15      /* hold switch, pulled up                    */
#define HOLD_ACTIVE_LOW 1
/* GP16: spare (HD66753 build uses it as WR; Bluetooth build: VBUS sense) */
#define PIN_PIEZO       17      /* PWM 0B -> piezo via NPN                   */

/* I2S to PCM5102A: BCLK and LRCK must be consecutive (PIO side-set). */
#define PIN_I2S_DIN     18
#define PIN_I2S_BCLK    19
#define PIN_I2S_LRCK    20
#define PIN_AMP_EN      22      /* TPA6132A2 EN (and DAC XSMT via RC)        */

#if BLUETOOTH
#define PIN_VBUS_DET    16      /* VBUS through 10k/20k divider (GP24 = radio) */
#else
#define PIN_VBUS_DET    24      /* VBUS through 10k/20k divider              */
#endif
#define PIN_VBAT_ADC    26      /* ADC0: battery through 1M/1M divider       */
#define VBAT_ADC_INPUT  0
#define VBAT_DIVIDER    2
#define PIN_PWR_CLR_N   27      /* power latch (74LVC1G74) CLR: low = off    */
#define PIN_PWR_SET_N   28      /* power latch PRE: pulse low = stay on      */

/* PIO / DMA allocation */
#define AUDIO_PIO       pio0
#define WHEEL_PIO       pio1
