#pragma once
#include <stdbool.h>
#include <stdint.h>

extern const char *sim_root;
void     sim_step(uint32_t dt_ms);
void     sim_screenshot(const char *path);
void     sim_wheel_push(uint32_t at, uint8_t buttons, bool touched, uint8_t pos);
bool     sim_wheel_idle(void);
void     sim_set_hold(bool on);
void     sim_audio_open(const char *path);
void     sim_audio_close(void);
uint32_t sim_audio_frames(void);
