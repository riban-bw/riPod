/* Music library database stored on the SD card under LIB_DIR.
 *
 *   lib.bin          header (counts)
 *   tracks.bin       track_t[ntracks], 512-byte records (one SD sector each)
 *   idx_<n>.bin      uint16 track ids, sorted per index (title/artist/album/genre)
 *   grp_<n>.bin      group_t[] ranges into an index (artists, albums, ...)
 *
 * Built by lib_scan() with an on-card external merge sort so memory use
 * stays bounded regardless of library size.                               */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "vfs.h"

typedef struct {
    char     path[224];
    char     title[80];
    char     artist[64];
    char     album[64];
    char     albumartist[48];
    char     genre[16];
    uint32_t duration_ms;
    uint16_t track, disc, year;
    uint8_t  codec;
    uint8_t  rsv[5];
} track_t;
_Static_assert(sizeof(track_t) == 512, "track_t must be one sector");

enum { IDX_TITLE, IDX_ARTIST, IDX_ALBUM, IDX_GENRE, IDX_COUNT };
/* Groups: artists and genres index into IDX_ARTIST / IDX_GENRE ranges;
 * artist-albums (sub-groups of an artist) index into IDX_ARTIST;
 * albums index into IDX_ALBUM. */
enum { GRP_ARTIST, GRP_ARTALB, GRP_ALBUM, GRP_GENRE, GRP_COUNT };

typedef struct {
    uint32_t start, count;         /* range in the group's index           */
    uint32_t sub_first, sub_count; /* artists: range in GRP_ARTALB         */
    char     name[64];
    char     name2[48];            /* albums: artist / "Various Artists"   */
} group_t;

/* A playable list = a contiguous range of one sorted index. */
typedef struct {
    uint8_t  idx;
    uint32_t start, count;
} tracklist_t;

/* Open file handles. Each execution context (UI, player) owns one so that
 * concurrent reads never share a file position. */
typedef struct {
    vfs_file *tracks;
    vfs_file *idx[IDX_COUNT];
    vfs_file *grp[GRP_COUNT];
} lib_handle_t;

typedef void (*lib_progress_fn)(const char *phase, const char *detail,
                                uint32_t done, uint32_t total);

bool     lib_load(void);                     /* reads header; false if none */
bool     lib_valid(void);
uint32_t lib_track_count(void);
uint32_t lib_group_count(int grp);

bool     lib_open(lib_handle_t *h);
void     lib_close(lib_handle_t *h);
bool     lib_get_track(lib_handle_t *h, uint16_t id, track_t *t);
int      lib_index_id(lib_handle_t *h, int idx, uint32_t pos);   /* -1 err */
bool     lib_get_group(lib_handle_t *h, int grp, uint32_t i, group_t *g);

/* Rebuilds the database from every supported file on the card. Playback
 * must be stopped and all handles closed. Uses ~140 KB of heap. */
bool     lib_scan(lib_progress_fn progress);

/* Extract tags + duration (tags.c). Missing fields fall back to file and
 * folder names (Artist/Album/NN Title.ogg layout). */
bool     tags_read(const char *path, track_t *t);
