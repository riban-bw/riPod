/* DLNA / UPnP media server client (dlna.c): finds ContentDirectory servers
 * with SSDP and browses them. A folder's contents are written to a file
 * of track_t records on the card, so large folders need no RAM:
 *
 *   folders     codec = CODEC_NONE, path = the server's object id
 *   songs       codec = the decoder, path = the http:// URL to stream
 *
 * Only songs the riPod can decode are listed. UI context; blocking. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "library.h"

#define DLNA_MAX_SERVERS 8
#define DLNA_MAX_ITEMS   3000          /* per folder                       */
#define DLNA_LEVELS      8             /* folder depth kept on the card    */
#define DLNA_DIR         LIB_DIR "/dlna"
#define IDX_DLNA         0xFE          /* tracklist_t.idx: a DLNA queue    */

typedef struct {
    char name[64];
    char control[192];                 /* ContentDirectory control URL     */
} dlna_server_t;

typedef void (*dlna_progress_fn)(uint32_t done, uint32_t total);

int  dlna_discover(dlna_server_t *out, int max, uint32_t ms);
/* Lists object_id's children into level file `level`. Returns the number
 * of records, or -1 if the server didn't answer. */
int  dlna_browse(const dlna_server_t *srv, const char *object_id, int level,
                 dlna_progress_fn progress);
bool dlna_record(int level, uint32_t i, track_t *t);
/* Copies the songs of level file `level` into queue file `q` (0 or 1) and
 * returns how many there are; *pos becomes record `sel`'s place among
 * them. */
int  dlna_make_queue(int level, uint32_t sel, int q, uint32_t *pos);
bool dlna_queue_track(int q, uint32_t i, track_t *t);

/* Parsers, exposed for tests. */
bool dlna_parse_ssdp(const char *reply, int len, char *location, int n);
bool dlna_parse_description(const char *xml, const char *location,
                            dlna_server_t *out);
