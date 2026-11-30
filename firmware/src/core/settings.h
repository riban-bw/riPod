#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t magic;
    uint8_t  volume;         /* 0..VOLUME_STEPS                  */
    uint8_t  shuffle;        /* 0 off, 1 songs                   */
    uint8_t  repeat;         /* repeat_t                         */
    uint8_t  backlight;      /* index into settings_backlight_s  */
    uint8_t  brightness;     /* percent (TFT) / contrast (mono)  */
    uint8_t  clicker;
    uint8_t  bt_on;          /* Bluetooth radio enabled          */
    uint8_t  rsv;
    /* resume point, saved at sleep */
    uint8_t  r_valid, r_shuffle, r_idx, r_rsv;
    uint32_t r_start, r_count, r_qpos, r_ms, r_seed, r_slot;
    uint8_t  bt_addr[6];     /* last headset, reconnected at boot */
    uint8_t  bt_rsv[2];
} settings_t;

extern settings_t settings;
extern const uint8_t settings_backlight_s[];   /* 0 = always on */
#define SETTINGS_BACKLIGHT_N 6

void settings_load(void);
bool settings_save(void);
