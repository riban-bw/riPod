#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "input.h"

void ui_init(void);
void ui_event(const event_t *e);
void ui_tick(uint32_t now);           /* redraws when needed */
void ui_invalidate(void);
void ui_show_volume(void);          /* volume bar on Now Playing, as when
                                       the wheel changes it */
void ui_lib_close(void);
void ui_lib_reopen(void);
void ui_scan_library(void);           /* blocking, with a progress screen */
void ui_message(const char *title, const char *line1, const char *line2);
void ui_message3(const char *title, const char *line1, const char *line2,
                 const char *line3);
void ui_splash(void);                  /* SPLASH_FILE text, or FW_NAME */
void ui_show_now_playing(void);
