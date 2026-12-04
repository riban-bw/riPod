/* TLV320DAC3100 DAC + headphone driver (src/target/codec_tlv320.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool codec_init(void);              /* reset and set up the headphone path    */
bool codec_set_rate(uint32_t fs);   /* fs >= TLV_MIN_FS, BCLK already running */
void codec_mute(bool mute);
void codec_shutdown(void);          /* quiet power-down before power is cut   */
