/* Build-time configuration shared by firmware and simulator. */
#pragma once

#define FW_NAME     "ribanPod"
#define FW_VERSION  "0.1.0"

/* ---- Display selection -------------------------------------------------
 * DISPLAY_ST7789  : replacement 2.0" 320x240 IPS TFT (default, recommended)
 * DISPLAY_HD66753 : original iPod 4G 160x128 4-gray LCD (experimental)    */
#if !defined(DISPLAY_ST7789) && !defined(DISPLAY_HD66753)
#define DISPLAY_ST7789 1
#endif

#if defined(DISPLAY_HD66753)
#define LCD_W        160
#define LCD_H        128
#define LCD_GRAY     1
#define UI_TITLE_H   16
#define UI_ROW_H     16
#define UI_MARGIN    4
#define FONT_MENU    font_menu_s
#define FONT_TITLE   font_title_s
#define FONT_SMALL   font_small_s
#define FONT_NP      font_np_s
#else
#define LCD_W        320
#define LCD_H        240
#define LCD_GRAY     0
#define UI_TITLE_H   24
#define UI_ROW_H     27
#define UI_MARGIN    10
#define FONT_MENU    font_menu_l
#define FONT_TITLE   font_title_l
#define FONT_SMALL   font_small_l
#define FONT_NP      font_np_l
#endif
#define UI_ROWS      ((LCD_H - UI_TITLE_H) / UI_ROW_H)

/* ---- Audio --------------------------------------------------------------- */
#define AUDIO_BUF_FRAMES   1024     /* stereo frames per DMA buffer          */
#define AUDIO_NUM_BUFS     8        /* ~186 ms of buffering at 44.1 kHz      */
#define VOLUME_STEPS       32       /* 0 = mute, 32 = 0 dB, 1.5 dB per step  */

/* ---- Library ------------------------------------------------------------- */
#define LIB_DIR            "/.ribanpod"
#define LIB_DIR_OLD        "/.ipodmicro"   /* renamed to LIB_DIR at boot     */

/* ---- Splash screen (startup and wake) ------------------------------------
 * Up to SPLASH_LINES lines of text from SPLASH_FILE on the card; FW_NAME if
 * the file is missing or blank.                                            */
#define SPLASH_FILE        "/splash.txt"
#define SPLASH_LINES       4
#define SPLASH_MS          1500     /* minimum time on screen                */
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
