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
uint32_t audio_rate(void);                    /* rate sent (after upsampling) */

/* Headphone output on/off (the DAC's XSMT soft mute). Safe from either
 * core; applied by audio_task(), which core 1 calls from its loop. */
void     audio_output_enable(bool on);
void     audio_task(void);

/* Mutes the DAC and waits for its soft-mute ramp, before its power is cut.
 * Core 0, after core 1 has been stopped. */
void     audio_shutdown(void);

/* Re-evaluates the headphone output after a sink change. */
void     board_amp_update(void);
