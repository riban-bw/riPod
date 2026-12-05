/* Wi-Fi Sync's web server: the HTTP side, independent of the network
 * stack, so the simulator runs the same code as the firmware.
 *
 *   GET  /                 the upload page (src/core/websync.c)
 *   PUT  /upload/<path>    body = file contents, saved as
 *                          WIFI_MUSIC_DIR/<path>; folders are created
 *   PUT  /firmware         body = ripod.uf2, checked (fwupdate.h) and kept
 *                          as FWU_FILE for the app to offer
 *
 * Each TCP connection gets a ws_conn. The network glue feeds received bytes
 * to ws_input(), sends what ws_output() returns, and closes the connection
 * once ws_finished() (every response carries "Connection: close").
 * ws_close() frees the ws_conn, and deletes an upload it didn't finish.
 * UI context only: uploads are written with vfs.h. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WS_MAX_CONN 4

typedef struct ws_conn ws_conn;

/* The buffers (about 26 KB) exist only between these, so they cost no RAM
 * during playback. ws_begin() also clears the statistics. */
bool     ws_begin(void);                   /* false if out of memory       */
void     ws_end(void);                     /* closes any connection        */

ws_conn *ws_open(void);                    /* NULL if all are in use       */
void     ws_input(ws_conn *c, const void *data, int len);
int      ws_output(ws_conn *c, const uint8_t **data); /* bytes ready, or 0 */
void     ws_sent(ws_conn *c, int n);       /* n bytes of that were sent    */
bool     ws_finished(ws_conn *c);          /* response sent: close it      */
void     ws_close(ws_conn *c);

typedef struct {
    int      files;                        /* uploads completed            */
    int      failed;
    bool     receiving;                    /* an upload is in progress     */
    char     current[64];                  /* its file name                */
    char     firmware[24];                 /* version of a firmware received */
    uint32_t last_activity_ms;             /* hal_millis() of the last byte */
} ws_stats_t;

void ws_get_stats(ws_stats_t *s);
