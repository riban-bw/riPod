/* ESP32-S3 pin assignment (e.g. ESP32-S3-DevKitC-1 with an N16R8 module).
 *
 * Avoided: GPIO19/20 (USB D-/D+, used for disk mode), GPIO26-32 (flash),
 * GPIO33-37 (octal PSRAM on R8 modules), GPIO43/44 (UART0 console) and the
 * strapping pins GPIO0/3/45/46. ADC inputs must be on ADC1 (GPIO1-10).
 * GPIO47/48 are in the VDD_SPI domain: 3.3 V on WROOM-1 N16R8, but check
 * your module. Some DevKitC revisions wire an RGB LED to GPIO38 or GPIO48;
 * it may flicker, which is harmless. */
#pragma once
#include "driver/gpio.h"

/* ST7789 TFT on SPI2 (FSPI) through the GPIO matrix */
#define LCD_SPI_HOST    SPI2_HOST
#define PIN_LCD_SCK     GPIO_NUM_39
#define PIN_LCD_MOSI    GPIO_NUM_40
#define PIN_LCD_DC      GPIO_NUM_41
#define PIN_LCD_CS      GPIO_NUM_42
#define PIN_LCD_RST     GPIO_NUM_38
#define PIN_LCD_BL      GPIO_NUM_21     /* LEDC -> backlight LED driver EN/PWM */
#define LCD_SPI_HZ      40000000        /* 80 MHz APB / 2; ST7789 max is 62.5 */

/* Click wheel (wheel is the clock master). CLK raises a GPIO interrupt. */
#define PIN_WHEEL_DATA  GPIO_NUM_4
#define PIN_WHEEL_CLK   GPIO_NUM_5

/* microSD on the SDMMC host, slot 1, any pins through the GPIO matrix */
#define PIN_SD_CLK      GPIO_NUM_12
#define PIN_SD_CMD      GPIO_NUM_11
#define PIN_SD_D0       GPIO_NUM_13
#define PIN_SD_D1       GPIO_NUM_14
#define PIN_SD_D2       GPIO_NUM_9
#define PIN_SD_D3       GPIO_NUM_10
#ifndef SD_BUS_WIDTH
#define SD_BUS_WIDTH    4               /* 1 frees D1-D3                      */
#endif

/* Status / misc */
#define PIN_CHG_N       GPIO_NUM_18     /* charger STAT, open drain, low = charging */
#define PIN_HOLD        GPIO_NUM_17     /* hold switch, pulled up               */
#define HOLD_ACTIVE_LOW 1
#define PIN_PIEZO       GPIO_NUM_47     /* LEDC -> piezo via NPN                 */

/* I2S to PCM5102A */
#define PIN_I2S_DIN     GPIO_NUM_6
#define PIN_I2S_BCLK    GPIO_NUM_7
#define PIN_I2S_LRCK    GPIO_NUM_15
#define PIN_AMP_EN      GPIO_NUM_16     /* TPA6132A2 EN (and DAC XSMT via RC)   */

#define PIN_VBUS_DET    GPIO_NUM_2      /* VBUS through 10k/20k divider; also
                                           the USB PHY's VBUS-valid input      */
#define PIN_VBAT_ADC    GPIO_NUM_1      /* ADC1 channel 0: battery, 1M/1M       */
#define VBAT_ADC_UNIT   ADC_UNIT_1
#define VBAT_ADC_CHAN   ADC_CHANNEL_0
#define VBAT_DIVIDER    2
#define PIN_PWR_CLR_N   GPIO_NUM_48     /* power latch CLR: low = off           */
#define PIN_PWR_SET_N   GPIO_NUM_8      /* power latch PRE: pulse low = stay on */
