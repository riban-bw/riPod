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

/* Interactive frontend hooks (unused by the scripted simulator). */
extern void (*sim_lcd_hook)(void);           /* framebuffer/backlight changed */
extern void (*sim_audio_sink)(const int16_t *frames, int n, uint32_t rate);
void     sim_fb_rgb(uint8_t *rgb, bool show_sleep);   /* LCD_W*LCD_H*3 bytes */
