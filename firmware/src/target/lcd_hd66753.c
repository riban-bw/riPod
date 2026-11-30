/* Original iPod 4G (monochrome) LCD: 160x128, 2 bpp, HD66753-compatible
 * controller on an 8-bit 8080-style bus. EXPERIMENTAL.
 *
 * Register numbers and the 16-bit-as-two-bytes transfer scheme follow the
 * HD66753 datasheet and Rockbox's lcd-ipod.c. The flex-cable pinout and
 * the panel's exact power/driver settings are NOT documented publicly:
 * verify them with a logic-analyser capture of a working 4G (see
 * docs/HARDWARE.md, "Reusing the original LCD") and adjust the init table.
 *
 * Bus cycle: RS=0 writes the register index (two bytes, high first);
 * RS=1 writes 16-bit data (two bytes, high first). WR strobes low.        */
#include "config.h"
#if defined(DISPLAY_HD66753)
#include "board.h"
#include "gfx.h"
#include "hal.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "pico/time.h"

#define R_START_OSC          0x00
#define R_DRV_OUTPUT_CONTROL 0x01
#define R_DRV_AC_CONTROL     0x02
#define R_POWER_CONTROL      0x03
#define R_CONTRAST_CONTROL   0x04
#define R_ENTRY_MODE         0x05
#define R_DISPLAY_CONTROL    0x07
#define R_RAM_WRITE_MASK     0x10
#define R_RAM_ADDR_SET       0x11
#define R_RAM_DATA           0x12

#ifndef HD_ROW_STRIDE_SHIFT
#define HD_ROW_STRIDE_SHIFT  5      /* GRAM address = (y << 5) + x/8      */
#endif
#ifndef HD_INVERT
#define HD_INVERT            0      /* 1 if the panel shows a negative    */
#endif

static const uint8_t data_pins[8] = { PIN_HD_D0, PIN_HD_D1, PIN_HD_D2, PIN_HD_D3,
                                      PIN_HD_D4, PIN_HD_D5, PIN_HD_D6, PIN_HD_D7 };
static uint32_t lut[256];
static uint32_t data_mask;
static int      contrast = 0x20;

static inline void bus_write(uint8_t b)
{
    gpio_put_masked(data_mask, lut[b]);
    gpio_put(PIN_HD_WR, 0);
    busy_wait_at_least_cycles(20);      /* tWRL >= ~100 ns at 150 MHz */
    gpio_put(PIN_HD_WR, 1);
    busy_wait_at_least_cycles(20);
}

static void write_reg(uint8_t reg)
{
    gpio_put(PIN_HD_RS, 0);
    bus_write(0);
    bus_write(reg);
}

static void write_data(uint16_t v)
{
    gpio_put(PIN_HD_RS, 1);
    bus_write((uint8_t)(v >> 8));
    bus_write((uint8_t)v);
}

static void reg_set(uint8_t reg, uint16_t v)
{
    write_reg(reg);
    write_data(v);
}

void lcd_init(void)
{
    data_mask = 0;
    for (int i = 0; i < 8; i++) {
        gpio_init(data_pins[i]);
        gpio_set_dir(data_pins[i], true);
        data_mask |= 1u << data_pins[i];
    }
    for (int b = 0; b < 256; b++) {
        uint32_t m = 0;
        for (int i = 0; i < 8; i++) if (b & (1 << i)) m |= 1u << data_pins[i];
        lut[b] = m;
    }
    gpio_init(PIN_HD_RS); gpio_set_dir(PIN_HD_RS, true);
    gpio_init(PIN_HD_WR); gpio_set_dir(PIN_HD_WR, true); gpio_put(PIN_HD_WR, 1);

    /* Backlight: same PWM pin as the TFT build (drives the LED via a FET). */
    gpio_set_function(PIN_LCD_BL, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(PIN_LCD_BL);
    pwm_set_wrap(slice, 999);
    pwm_set_clkdiv(slice, 6.0f);
    pwm_set_enabled(slice, true);

    /* Starting-point init sequence; values to be confirmed on hardware. */
    reg_set(R_START_OSC, 0x0001);
    sleep_ms(20);
    reg_set(R_POWER_CONTROL, 0x1A0C);          /* booster + op-amp on    */
    sleep_ms(50);
    reg_set(R_DRV_OUTPUT_CONTROL, 0x000F);     /* 128 lines (NL=15)      */
    reg_set(R_DRV_AC_CONTROL, 0x0000);
    reg_set(R_CONTRAST_CONTROL, (uint16_t)(0x0400 | contrast));
    reg_set(R_ENTRY_MODE, 0x0010);             /* address increment      */
    reg_set(R_RAM_WRITE_MASK, 0x0000);
    reg_set(R_DISPLAY_CONTROL, 0x0003);        /* display on             */
}

static inline unsigned gray2(color_t c)
{
    unsigned r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
    unsigned l = (r * 77 + g * 151 + b * 28) >> 8;   /* 0..255 luma */
    unsigned lvl = 3 - (l + 42) / 85;                /* 0 = white, 3 = black */
    return HD_INVERT ? 3 - lvl : lvl;
}

void lcd_update(int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > LCD_H) y1 = LCD_H;
    for (int y = y0; y < y1; y++) {
        reg_set(R_RAM_ADDR_SET, (uint16_t)(y << HD_ROW_STRIDE_SHIFT));
        write_reg(R_RAM_DATA);
        gpio_put(PIN_HD_RS, 1);
        for (int x = 0; x < LCD_W; x += 8) {
            uint16_t w = 0;
            for (int i = 0; i < 8; i++) w = (uint16_t)((w << 2) | gray2(gfx_fb[y][x + i]));
            bus_write((uint8_t)(w >> 8));
            bus_write((uint8_t)w);
        }
    }
}

void lcd_backlight(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pwm_set_gpio_level(PIN_LCD_BL, (uint16_t)(pct * 10));
}

void lcd_contrast(int pct)
{
    contrast = pct * 0x3F / 100;
    reg_set(R_CONTRAST_CONTROL, (uint16_t)(0x0400 | contrast));
}

void lcd_sleep(bool s)
{
    reg_set(R_DISPLAY_CONTROL, s ? 0x0000 : 0x0003);
}
#endif
