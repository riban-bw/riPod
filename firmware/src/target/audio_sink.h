/* Target-internal audio routing between the I2S DAC and Bluetooth. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* true: the I2S DMA plays silence and audio_pull() drains the ring. */
void     audio_set_sink_bt(bool bt);
bool     audio_sink_is_bt(void);
/* Copies up to `frames` stereo frames out of the ring (Bluetooth encoder).
 * Returns the number copied; 0 while paused. Safe from either core. */
int      audio_pull(int16_t *dst, int frames);
uint32_t audio_rate(void);                    /* current sample rate */

/* Re-evaluates the headphone amp enable after a sink change. */
void     board_amp_update(void);
