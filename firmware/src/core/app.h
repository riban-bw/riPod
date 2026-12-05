#pragma once

void app_init(void);        /* UI context, after player_init()            */
void app_tick(void);        /* call continuously from the UI context      */
void app_save_resume(void);
void app_wifi_sync(void);         /* Settings > Wi-Fi Sync: stop playback,
                                     join WIFI_FILE's network and take
                                     uploads until MENU                     */
void app_firmware_update(void);   /* wait for a computer, then restart into
                                     the USB bootloader (MENU cancels)      */
