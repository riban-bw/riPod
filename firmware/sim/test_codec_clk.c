/* Host test for the TLV320DAC3100 clock solver (src/target/codec_tlv320_clk.h).
 * Every sample rate the player can produce must get a valid clock tree that
 * reproduces fs exactly. Rates under 16 kHz are upsampled by the I2S driver
 * first, so they are tested at the rate the codec actually sees. */
#include <stdio.h>
#include "../src/target/codec_tlv320_clk.h"

int main(void)
{
    static const uint32_t rates[] = { 8000, 11025, 12000, 16000, 22050, 24000, 32000,
                                      44100, 48000, 64000, 88200, 96000, 176400, 192000 };
    int fail = 0;
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        uint32_t fs = rates[i], up = 1;
        while (fs * up < TLV_MIN_FS) up++;               /* as audio_set_rate() */
        uint32_t f = fs * up;
        tlv_clk_t c;
        if (!tlv_clk_solve(f, &c)) {
            printf("FAIL: no clock tree for %u Hz\n", f);
            fail = 1;
            continue;
        }
        double pll = 32.0 * f * c.r * c.j;
        double got = pll / ((double)c.ndac * c.mdac * c.dosr);
        double mod = (double)f * c.dosr;
        int ok = got == (double)f && pll >= 80e6 && pll <= 110e6 && pll / c.ndac <= 49.152e6 &&
                 mod >= 2.8e6 && mod <= 6.2e6 && c.dosr % 8 == 0;
        printf("%6u Hz (x%u -> %6u): R=%u J=%2u NDAC=%2u MDAC=%2u DOSR=%3u  PLL %.3f MHz%s%s\n",
               fs, up, f, c.r, c.j, c.ndac, c.mdac, c.dosr, pll / 1e6,
               c.mdac * c.dosr >= 256 ? "" : "  (MDAC*DOSR < 256)", ok ? "" : "  FAIL");
        if (!ok) fail = 1;
    }
    if (!fail) printf("codec clock trees ok\n");
    return fail;
}
