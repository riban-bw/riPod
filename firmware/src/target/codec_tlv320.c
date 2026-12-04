/* TI TLV320DAC3100 stereo DAC with headphone driver (Adafruit 6309
 * breakout), controlled over I2C0. The DAC's PLL runs from the I2S bit
 * clock, so no MCLK is needed. The headphone outputs (HPL/HPR pads) are
 * wired to the iPod's own jack; the breakout's jack and speaker amp are
 * unused.
 *
 * All calls come from core 1 (the audio core), except codec_shutdown(),
 * which core 0 calls after core 1 has been stopped.
 *
 * Register values: TLV320DAC3100 datasheet (SLAS671), cross-checked with
 * Adafruit's TLV320 drivers. Items marked VERIFY need checking on hardware. */
#include "codec_tlv320.h"
#include <stdio.h>
#include "board.h"
#include "codec_tlv320_clk.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

#define TLV_ADDR        0x18
#define I2C_TIMEOUT_US  2000

/* Output level. The software volume (32 x 1.5 dB) works below this.
 * DAC digital gain in 0.5 dB steps (signed, -127..+48); headphone driver
 * gain 0..9 dB. VERIFY by ear at full volume: lower CODEC_DAC_HALF_DB
 * (e.g. -12 = -6 dB) for sensitive in-ear headphones. */
#ifndef CODEC_DAC_HALF_DB
#define CODEC_DAC_HALF_DB  0
#endif
#ifndef CODEC_HP_GAIN_DB
#define CODEC_HP_GAIN_DB   0
#endif

static uint8_t page = 0xFF;
static bool    present;

static bool wr(uint8_t pg, uint8_t reg, uint8_t val)
{
    if (pg != page) {
        uint8_t sel[2] = { 0x00, pg };
        if (i2c_write_timeout_us(CODEC_I2C, TLV_ADDR, sel, 2, false, I2C_TIMEOUT_US) != 2) {
            page = 0xFF;
            return false;
        }
        page = pg;
    }
    uint8_t b[2] = { reg, val };
    return i2c_write_timeout_us(CODEC_I2C, TLV_ADDR, b, 2, false, I2C_TIMEOUT_US) == 2;
}

bool codec_init(void)
{
    i2c_init(CODEC_I2C, CODEC_I2C_HZ);
    gpio_set_function(PIN_I2C_SDA, GPIO_FUNC_I2C);   /* 10k pull-ups on the breakout */
    gpio_set_function(PIN_I2C_SCL, GPIO_FUNC_I2C);

    gpio_init(PIN_CODEC_RST);
    gpio_set_dir(PIN_CODEC_RST, true);
    gpio_put(PIN_CODEC_RST, 0);
    sleep_ms(2);
    gpio_put(PIN_CODEC_RST, 1);
    sleep_ms(2);

    page = 0xFF;
    present = wr(0, 0x01, 0x01);                     /* software reset */
    if (!present) {
        printf("codec: no TLV320DAC3100 at 0x%02x\n", TLV_ADDR);
        return false;
    }
    sleep_ms(10);
    page = 0xFF;

    uint8_t dac_vol = (uint8_t)(int8_t)CODEC_DAC_HALF_DB;
    uint8_t hp_drv  = (uint8_t)((CODEC_HP_GAIN_DB & 0x0F) << 3 | 0x04);   /* bit 2: unmuted */

    wr(0, 0x1B, 0x00);      /* I2S, 16-bit words, BCLK and WCLK are inputs     */
    wr(0, 0x40, 0x0C);      /* both DAC channels muted until playback          */
    wr(0, 0x41, dac_vol);   /* left DAC digital volume                         */
    wr(0, 0x42, dac_vol);   /* right DAC digital volume                        */

    wr(1, 0x21, 0x4E);      /* de-pop: 800 ms driver power-up, 4 ms ramp steps */
    wr(1, 0x23, 0x44);      /* left DAC -> left mixer, right DAC -> right mixer */
    wr(1, 0x24, 0x80);      /* left analog volume routed to HPL, 0 dB          */
    wr(1, 0x25, 0x80);      /* right analog volume routed to HPR, 0 dB         */
    wr(1, 0x28, hp_drv);    /* HPL driver gain, unmuted                        */
    wr(1, 0x29, hp_drv);    /* HPR driver gain, unmuted                        */
    wr(1, 0x1F, 0xD4);      /* HPL + HPR on, common mode 1.65 V (bit 2 = 1)    */
    return true;
}

bool codec_set_rate(uint32_t fs)
{
    if (!present) return false;
    tlv_clk_t c = { 0 };
    if (!tlv_clk_solve(fs, &c)) {
        printf("codec: no clock setup for %lu Hz\n", (unsigned long)fs);
        return false;
    }
    /* Power the DACs, dividers and PLL down while the clocks change. */
    wr(0, 0x3F, 0x14);                               /* DACs off, paths kept */
    wr(0, 0x0B, 0x00);                               /* NDAC off */
    wr(0, 0x0C, 0x00);                               /* MDAC off */
    wr(0, 0x05, (uint8_t)(0x10 | c.r));              /* PLL off, P = 1, R */
    wr(0, 0x04, 0x07);                               /* PLL_CLKIN = BCLK, CODEC_CLKIN = PLL */
    wr(0, 0x06, c.j);                                /* J */
    wr(0, 0x07, 0x00);                               /* D = 0 */
    wr(0, 0x08, 0x00);
    wr(0, 0x05, (uint8_t)(0x90 | c.r));              /* PLL on */
    sleep_ms(10);                                    /* PLL lock */
    wr(0, 0x0B, (uint8_t)(0x80 | c.ndac));
    wr(0, 0x0C, (uint8_t)(0x80 | c.mdac));
    wr(0, 0x0D, (uint8_t)(c.dosr >> 8));
    wr(0, 0x0E, (uint8_t)c.dosr);
    return wr(0, 0x3F, 0xD4);                        /* DACs on: L->left, R->right, soft step */
}

void codec_mute(bool mute)
{
    if (present) wr(0, 0x40, mute ? 0x0C : 0x00);    /* soft-stepped */
}

void codec_shutdown(void)
{
    if (!present) return;
    wr(0, 0x40, 0x0C);                               /* mute */
    sleep_ms(20);
    wr(1, 0x1F, 0x04);                               /* headphone drivers off */
    sleep_ms(50);
    wr(0, 0x3F, 0x14);                               /* DACs off */
}
