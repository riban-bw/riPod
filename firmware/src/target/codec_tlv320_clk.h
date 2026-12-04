/* TLV320DAC3100 clock-tree solver, header-only so it can be unit tested on
 * the host (sim/test_codec_clk.c).
 *
 * The codec has no MCLK here: its PLL multiplies the I2S bit clock, which
 * is 32 x fs (16-bit stereo). With P = 1 and D = 0:
 *
 *   PLL_CLK  = BCLK x R x J                    80 .. 110 MHz
 *   DAC_CLK  = PLL_CLK / NDAC                  <= 49.152 MHz
 *   DAC_MOD  = DAC_CLK / MDAC = DOSR x fs      2.8 .. 6.2 MHz
 *   fs       = PLL_CLK / (NDAC x MDAC x DOSR)  so NDAC x MDAC x DOSR = 32 R J
 *   PLL_CLKIN / P = BCLK                       >= 512 kHz, so fs >= 16 kHz
 *
 * Solutions with MDAC x DOSR >= 256 are preferred: that leaves the default
 * processing block (PRB_P1) its instruction budget. Limits are from the
 * TLV320DAC3100 datasheet, section "Clock Generation and PLL". */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  r, j;          /* PLL (P = 1, D = 0) */
    uint8_t  ndac, mdac;
    uint16_t dosr;
} tlv_clk_t;

#define TLV_MIN_FS 16000u   /* lowest rate the PLL can lock to from BCLK */

static inline bool tlv_clk_solve(uint32_t fs, tlv_clk_t *out)
{
    const uint64_t bclk = (uint64_t)fs * 32u;
    if (bclk < 512000u || bclk > 20000000u) return false;
    int best = -1;
    for (uint32_t r = 1; r <= 4; r++) {
        for (uint32_t j = 4; j <= 63; j++) {
            uint64_t pll = bclk * r * j;
            if (pll < 80000000u || pll > 110000000u) continue;
            uint32_t total = 32u * r * j;            /* NDAC x MDAC x DOSR */
            for (uint32_t dosr = 8; dosr <= 1016; dosr += 8) {
                if (total % dosr) continue;
                uint64_t mod = (uint64_t)fs * dosr;
                if (mod < 2800000u || mod > 6200000u) continue;
                uint32_t nm = total / dosr;
                for (uint32_t ndac = 1; ndac <= 127 && ndac <= nm; ndac++) {
                    if (nm % ndac) continue;
                    uint32_t mdac = nm / ndac;
                    if (mdac > 127 || pll / ndac > 49152000u) continue;
                    /* Prefer: processing-block budget, then a power-of-
                     * two DOSR (the datasheet's usual setups), then a high
                     * modulator rate (better filtering), then low PLL. */
                    int score = (mdac * dosr >= 256 ? 1 << 26 : 0) +
                                ((dosr & (dosr - 1)) == 0 ? 1 << 25 : 0) +
                                (int)(mod / 1000u) * 256 - (int)(pll / 1000000u);
                    if (score > best) {
                        best = score;
                        out->r = (uint8_t)r;
                        out->j = (uint8_t)j;
                        out->ndac = (uint8_t)ndac;
                        out->mdac = (uint8_t)mdac;
                        out->dosr = (uint16_t)dosr;
                    }
                }
            }
        }
    }
    return best >= 0;
}
