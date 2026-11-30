/* Playback engine. player_task() runs in the audio context (core 1 on the
 * RP2350); every other function is called from the UI context and only
 * posts a command or copies a status snapshot. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "library.h"

typedef enum { PS_STOPPED, PS_PLAYING, PS_PAUSED } pstate_t;
typedef enum { REPEAT_OFF, REPEAT_ONE, REPEAT_ALL } repeat_t;

typedef struct {
    pstate_t    state;
    bool        have_queue;
    tracklist_t list;
    uint32_t    qpos, qlen;      /* position in queue (0-based), length   */
    bool        shuffle;
    uint32_t    seed;
    uint32_t    slot;            /* shuffle: list index played first      */
    uint32_t    pos_ms, len_ms;
    uint32_t    track_seq;       /* changes whenever the track changes    */
    char        title[80], artist[64], album[64];
} player_info_t;

void player_init(void);
void player_task(void);                    /* audio context only */

void player_get_info(player_info_t *out);
void player_play(const tracklist_t *l, uint32_t start, bool shuffle);
void player_resume(const tracklist_t *l, uint32_t qpos, uint32_t ms,
                   bool shuffle, uint32_t seed, uint32_t slot); /* paused */
void player_toggle(void);
void player_next(void);
void player_prev(void);
void player_seek_rel(int32_t ms);
void player_seek_to(uint32_t ms);
void player_set_volume(int v);             /* 0..VOLUME_STEPS */
int  player_get_volume(void);
void player_set_unity_gain(bool on);       /* ignore the volume: a Bluetooth
                                              headset applies it instead */
void player_set_repeat(repeat_t r);
void player_set_shuffle(bool on);          /* reshuffles the current queue */
void player_shutdown(void);                /* blocks until stopped and the
                                              library/codec files are closed */
