/* Diagnostics without a serial adapter (diag.c): the log, kept across
 * restarts and shown as LOG.TXT on the RIPOD-FW drive, and a watchdog
 * for core 0 run by core 1. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void diag_init(void);                 /* core 0, before the first printf     */
void diag_watch(void);                /* core 1's loop: notices a stuck core 0 */
uint32_t diag_log_size(void);         /* bytes of log text                   */
void diag_log_read(uint32_t off, char *out, uint32_t n);   /* oldest first   */

/* Core 0 is making progress. Called from its main loop and from the long
 * jobs that don't return to it for a while (card, flash, display, network
 * waits). Calls from core 1 are ignored. */
extern volatile uint32_t diag_beats;
void diag_beat(void);
