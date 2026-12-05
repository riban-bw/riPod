/* Target-internal entry points shared by main.c and the drivers. */
#pragma once
#include <stdbool.h>

void board_init(void);          /* hal_rp2350.c: peripheral power, ADC, piezo   */
void clickwheel_init(void);     /* clickwheel.c                                 */
void bt_init(void);             /* bt_a2dp.c: CYW43 radio + BTstack             */
bool bt_radio_ok(void);         /* bt_a2dp.c: CYW43 started (VBUS sense, LED)   */
void fwflash_init(void);        /* fwflash.c: XIP windows (pairings, spare)     */
void hal_reboot_prepare(void);  /* hal_rp2350.c: stop audio and radio first     */
