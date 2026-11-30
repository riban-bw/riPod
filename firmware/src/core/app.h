#pragma once

void app_init(void);        /* UI context, after player_init()            */
void app_tick(void);        /* call continuously from the UI context      */
void app_save_resume(void);
