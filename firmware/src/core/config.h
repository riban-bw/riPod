/* Build-time configuration shared by firmware and simulator. */
#pragma once

#define FW_NAME     "riPod"
#define FW_WAIT_MS  120000u     /* Update Firmware gives up waiting for USB */
#define FW_VERSION  "0.1.0"

/* ---- Display: 2.0" 320x240 ST7789V IPS TFT (landscape) ------------------ */
#define LCD_W        320
#define LCD_H        240
#define UI_TITLE_H   24
#define UI_ROW_H     27
#define UI_MARGIN    10
#define FONT_MENU    font_menu_l
#define FONT_TITLE   font_title_l
#define FONT_SMALL   font_small_l
#define FONT_NP      font_np_l
#define UI_ROWS      ((LCD_H - UI_TITLE_H) / UI_ROW_H)

/* ---- Audio --------------------------------------------------------------- */
#define AUDIO_BUF_FRAMES   1024     /* stereo frames per DMA buffer          */
#define AUDIO_NUM_BUFS     8        /* ~186 ms of buffering at 44.1 kHz      */
#define VOLUME_STEPS       32       /* 0 = mute, 32 = 0 dB, 1.5 dB per step  */

/* ---- Library ------------------------------------------------------------- */
#define LIB_DIR            "/.ripod"
#define LIB_DIR_OLD        "/.ribanpod"    /* earlier names, renamed to      */
#define LIB_DIR_OLDER      "/.ipodmicro"   /* LIB_DIR at boot                */

/* ---- Splash screen (startup and wake) ------------------------------------
 * Up to SPLASH_LINES lines of text from SPLASH_FILE on the card; FW_NAME if
 * the file is missing or blank.                                            */
#define SPLASH_FILE        "/splash.txt"
#define SPLASH_LINES       4
#define SPLASH_MS          1500     /* minimum time on screen                */
/* ---- Wi-Fi (Settings > Wi-Fi) -------------------------------------------
 * An optional WIFI_FILE sets up Wi-Fi at startup: the network name on its
 * first line, the password on its second (none for an open network).
 * Wi-Fi Sync's uploads go under WIFI_MUSIC_DIR. */
#define WIFI_FILE          "/wifi.txt"
#define WIFI_HOSTNAME      "ripod"          /* http://ripod.local          */
#define WIFI_MUSIC_DIR     "/Music"
#define WIFI_IDLE_MS       (10u * 60u * 1000u)  /* stop after 10 min idle  */

/* ---- Firmware update over Wi-Fi (fwupdate.c) ----------------------------- */
#define FWU_MIN_MV         3600     /* on battery, don't start below this    */
#define FWU_ASK_MS         (60u * 1000u)    /* "Install?" gives up after     */

/* ---- Network streaming (DLNA) ------------------------------------------ */
#define STREAM_RX_BUF      (32 * 1024)  /* read-ahead per HTTP stream       */

#define LIB_MAX_TRACKS     30000    /* track ids are uint16                  */
#define LIB_SCAN_MAX_DEPTH 8
#ifndef LIB_SORT_CHUNK
#define LIB_SORT_CHUNK     1024     /* records sorted in RAM per run (128 KB)*/
#endif

/* ---- Click wheel ---------------------------------------------------------
 * The wheel reports an absolute position 0..95 per revolution.            */
#define WHEEL_POSITIONS    96
#define WHEEL_UNITS_PER_STEP 4      /* 24 detents per revolution             */
#ifndef WHEEL_INVERT
#define WHEEL_INVERT       0        /* set to 1 if scrolling runs backwards  */
#endif
#define BTN_HOLD_MS        600      /* long-press threshold                  */
#define BTN_REPEAT_MS      100
#define SLEEP_HOLD_MS      2000     /* hold PLAY this long to sleep          */
