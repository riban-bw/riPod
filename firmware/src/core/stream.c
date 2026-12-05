#include "stream.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "config.h"
#include "http.h"
#include "vfs.h"

/* Forward seeks shorter than this read and discard instead of reconnecting. */
#define SKIP_MAX (64 * 1024)
/* Decoders look at the end of a file when they open it (Tremor walks
 * backwards to the last page for the length, MP3 looks for an ID3v1 tag).
 * The first time that happens, the last TAIL_MAX bytes are fetched in one
 * request and served from memory until reading moves elsewhere. */
#define TAIL_MAX (16 * 1024)

struct stream {
    vfs_file *f;                /* local file, or NULL for HTTP */
    http_t    h;
    bool      open;             /* h is connected ...                       */
    uint32_t  hpos;             /* ... and positioned here                  */
    uint32_t  pos, size;        /* the reader's position; size, 0 unknown   */
    uint8_t  *tail;             /* the last tail_len bytes, or NULL         */
    uint32_t  tail_len;
    char      url[];
};

bool stream_is_url(const char *path) { return !strncasecmp(path, "http://", 7); }

static void disconnect(stream_t *s)
{
    if (s->open) http_close(&s->h);
    s->open = false;
}

static bool connect_at(stream_t *s, uint32_t pos)
{
    disconnect(s);
    if (!http_open(&s->h, "GET", s->url, NULL, NULL, pos, STREAM_RX_BUF)) return false;
    s->open = true;
    if (s->h.status != 200 && s->h.status != 206) { disconnect(s); return false; }
    if (s->h.total) s->size = s->h.total;
    s->hpos = s->h.start;
    if (s->hpos > pos) { disconnect(s); return false; }
    return true;            /* a server that ignores the range: skip() */
}

/* Reads and discards up to pos on the open connection. */
static bool skip(stream_t *s, uint32_t pos)
{
    uint8_t junk[512];
    while (s->hpos < pos) {
        int k = pos - s->hpos < sizeof junk ? (int)(pos - s->hpos) : (int)sizeof junk;
        int r = http_read(&s->h, junk, k);
        if (r <= 0) return false;
        s->hpos += (uint32_t)r;
    }
    return true;
}

static bool near_ahead(const stream_t *s, uint32_t pos)
{
    return s->open && pos >= s->hpos && pos - s->hpos <= SKIP_MAX;
}

static bool load_tail(stream_t *s)
{
    uint32_t len = s->size < TAIL_MAX ? s->size : TAIL_MAX, at = s->size - len;
    if (!(s->tail = malloc(len))) return false;
    uint32_t got = 0;
    if (connect_at(s, at) && skip(s, at))
        while (got < len) {
            int r = http_read(&s->h, s->tail + got, (int)(len - got));
            if (r <= 0) break;
            got += (uint32_t)r;
        }
    disconnect(s);
    if (got != len) { free(s->tail); s->tail = NULL; return false; }
    s->tail_len = len;
    return true;
}

stream_t *stream_open(const char *path)
{
    bool url = stream_is_url(path);
    stream_t *s = calloc(1, sizeof *s + (url ? strlen(path) + 1 : 0));
    if (!s) return NULL;
    if (!url) {
        if (!(s->f = vfs_open(path, VFS_READ))) { free(s); return NULL; }
        s->size = vfs_size(s->f);
        return s;
    }
    strcpy(s->url, path);
    if (!connect_at(s, 0)) { stream_close(s); return NULL; }
    return s;
}

int stream_read(stream_t *s, void *buf, int len)
{
    if (s->f) return vfs_read(s->f, buf, len);
    if (s->size && s->pos >= s->size) return 0;
    bool in_tail_zone = s->size && s->pos >= s->size - (s->size < TAIL_MAX ? s->size : TAIL_MAX);
    if (!s->tail && in_tail_zone && !near_ahead(s, s->pos)) load_tail(s);
    uint32_t tail_at = s->size - s->tail_len;
    if (s->tail && s->pos >= tail_at) {         /* from memory */
        uint32_t k = s->size - s->pos < (uint32_t)len ? s->size - s->pos : (uint32_t)len;
        memcpy(buf, s->tail + (s->pos - tail_at), k);
        s->pos += k;
        return (int)k;
    }
    if (s->tail) { free(s->tail); s->tail = NULL; s->tail_len = 0; }   /* streaming again */
    if (!near_ahead(s, s->pos) && !connect_at(s, s->pos)) return -1;
    if (!skip(s, s->pos)) return -1;
    int got = 0;
    while (got < len) {                         /* fill the request, like a file */
        int r = http_read(&s->h, (uint8_t *)buf + got, len - got);
        if (r <= 0) { if (r < 0 && !got) return -1; break; }
        got += r;
        s->hpos += (uint32_t)r;
    }
    s->pos = s->hpos;
    return got;
}

/* Seeks only move the position; the next read fetches from there. */
bool stream_seek(stream_t *s, uint32_t pos)
{
    if (s->f) return vfs_seek(s->f, pos);
    if (s->size && pos > s->size) return false;
    s->pos = pos;
    return true;
}

uint32_t stream_tell(stream_t *s) { return s->f ? vfs_tell(s->f) : s->pos; }
uint32_t stream_size(stream_t *s) { return s->size; }

void stream_close(stream_t *s)
{
    if (!s) return;
    if (s->f) vfs_close(s->f);
    disconnect(s);
    free(s->tail);
    free(s);
}
