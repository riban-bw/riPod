/* Lightweight metadata readers. These never allocate: Vorbis comment
 * headers can hold megabytes of embedded cover art, so the parser streams
 * the comment packet and only keeps the first bytes of each field. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "codec.h"
#include "library.h"

/* ---- buffered byte reader ---- */
typedef struct {
    vfs_file *f;
    uint8_t   buf[512];
    int       len, pos;
} brd_t;

static int brd_getc(brd_t *r)
{
    if (r->pos >= r->len) {
        r->len = vfs_read(r->f, r->buf, sizeof r->buf);
        r->pos = 0;
        if (r->len <= 0) { r->len = 0; return -1; }
    }
    return r->buf[r->pos++];
}

static bool brd_read(brd_t *r, uint8_t *dst, int n)
{
    while (n--) {
        int c = brd_getc(r);
        if (c < 0) return false;
        *dst++ = (uint8_t)c;
    }
    return true;
}

static bool brd_skip(brd_t *r, uint32_t n)
{
    uint32_t avail = (uint32_t)(r->len - r->pos);
    if (n <= avail) { r->pos += n; return true; }
    uint32_t target = vfs_tell(r->f) + (n - avail);
    if (target > vfs_size(r->f)) return false;
    r->len = r->pos = 0;
    return vfs_seek(r->f, target);
}

/* ---- Ogg packet stream (single logical stream assumed) ---- */
typedef struct {
    brd_t  *r;
    uint8_t lace[255];
    int     nseg, segi, left;
} ogs_t;

static bool ogs_page(ogs_t *s)
{
    uint8_t h[27];
    if (!brd_read(s->r, h, 27) || memcmp(h, "OggS", 4) || h[4] != 0) return false;
    s->nseg = h[26];
    return brd_read(s->r, s->lace, s->nseg);
}

/* Next byte of the current packet, or -1 at its end. */
static int ogs_getc(ogs_t *s)
{
    while (s->left == 0) {
        if (s->segi >= 0 && s->segi < s->nseg && s->lace[s->segi] < 255) return -1;
        if (++s->segi >= s->nseg) {
            if (!ogs_page(s)) return -1;
            s->segi = 0;
        }
        s->left = s->lace[s->segi];
    }
    s->left--;
    return brd_getc(s->r);
}

static bool ogs_skip(ogs_t *s, uint32_t n)
{
    while (n) {
        if (s->left == 0) {
            if (ogs_getc(s) < 0) return false;
            n--;
            continue;
        }
        uint32_t k = n < (uint32_t)s->left ? n : (uint32_t)s->left;
        if (!brd_skip(s->r, k)) return false;
        s->left -= k;
        n -= k;
    }
    return true;
}

static bool ogs_next_packet(ogs_t *s)
{
    while (ogs_getc(s) >= 0) {}
    if (++s->segi >= s->nseg) {
        if (!ogs_page(s)) return false;
        s->segi = 0;
    }
    s->left = s->lace[s->segi];
    return true;
}

static bool ogs_u32(ogs_t *s, uint32_t *v)
{
    uint32_t x = 0;
    for (int i = 0; i < 4; i++) {
        int c = ogs_getc(s);
        if (c < 0) return false;
        x |= (uint32_t)c << (8 * i);
    }
    *v = x;
    return true;
}

/* ---- field handling shared by Vorbis comments and RIFF INFO ---- */
static void copy_field(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((uint8_t)src[n] & 0xC0) == 0x80) n--;   /* UTF-8 safe */
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void set_tag(track_t *t, const char *key, const char *val)
{
    if (!*val) return;
    if (!strcasecmp(key, "TITLE"))              copy_field(t->title, sizeof t->title, val);
    else if (!strcasecmp(key, "ARTIST"))        { if (!t->artist[0]) copy_field(t->artist, sizeof t->artist, val); }
    else if (!strcasecmp(key, "ALBUM"))         copy_field(t->album, sizeof t->album, val);
    else if (!strcasecmp(key, "ALBUMARTIST") ||
             !strcasecmp(key, "ALBUM ARTIST"))  copy_field(t->albumartist, sizeof t->albumartist, val);
    else if (!strcasecmp(key, "GENRE"))         copy_field(t->genre, sizeof t->genre, val);
    else if (!strcasecmp(key, "TRACKNUMBER"))   t->track = (uint16_t)atoi(val);
    else if (!strcasecmp(key, "DISCNUMBER"))    t->disc = (uint16_t)atoi(val);
    else if (!strcasecmp(key, "DATE") ||
             !strcasecmp(key, "YEAR"))          t->year = (uint16_t)atoi(val);
}

/* ---- Ogg Vorbis ---- */
static uint32_t ogg_last_granule_ms(vfs_file *f, uint32_t rate)
{
    static uint8_t win[4096];
    uint32_t size = vfs_size(f), end = size;
    int64_t granule = -1;
    /* Walk backwards in overlapping windows until a page header is found. */
    for (int tries = 0; tries < 16 && granule < 0 && end > 0; tries++) {
        uint32_t start = end > sizeof win ? end - sizeof win : 0;
        uint32_t n = end - start;
        if (!vfs_seek(f, start) || vfs_read(f, win, (int)n) != (int)n) break;
        for (int i = (int)n - 27; i >= 0; i--) {
            if (memcmp(win + i, "OggS", 4) || win[i + 4] != 0) continue;
            int64_t g = 0;
            for (int b = 7; b >= 0; b--) g = (g << 8) | win[i + 6 + b];
            if (g >= 0) { granule = g; break; }
        }
        if (start == 0) break;
        end = start + 27;          /* overlap so a split header is not missed */
    }
    if (granule < 0 || !rate) return 0;
    return (uint32_t)(granule * 1000 / rate);
}

static bool read_vorbis(vfs_file *f, track_t *t)
{
    brd_t r = { .f = f };
    ogs_t s = { .r = &r, .segi = -1 };
    uint8_t id[30];

    /* Packet 1: identification header */
    for (int i = 0; i < 30; i++) {
        int c = ogs_getc(&s);
        if (c < 0) return false;
        id[i] = (uint8_t)c;
    }
    if (id[0] != 1 || memcmp(id + 1, "vorbis", 6)) return false;
    uint32_t rate = id[12] | id[13] << 8 | id[14] << 16 | (uint32_t)id[15] << 24;

    /* Packet 2: comment header */
    if (!ogs_next_packet(&s)) return false;
    uint8_t hdr[7];
    for (int i = 0; i < 7; i++) {
        int c = ogs_getc(&s);
        if (c < 0) return false;
        hdr[i] = (uint8_t)c;
    }
    if (hdr[0] != 3 || memcmp(hdr + 1, "vorbis", 6)) return false;
    uint32_t vlen, count;
    if (!ogs_u32(&s, &vlen) || !ogs_skip(&s, vlen) || !ogs_u32(&s, &count)) return false;

    char field[160];
    for (uint32_t i = 0; i < count && i < 1000; i++) {
        uint32_t len;
        if (!ogs_u32(&s, &len)) break;
        uint32_t keep = len < sizeof field - 1 ? len : sizeof field - 1;
        uint32_t k = 0;
        for (; k < keep; k++) {
            int c = ogs_getc(&s);
            if (c < 0) break;
            field[k] = (char)c;
        }
        field[k] = 0;
        if (k < keep || !ogs_skip(&s, len - keep)) break;
        char *eq = strchr(field, '=');
        if (eq) { *eq = 0; set_tag(t, field, eq + 1); }
    }
    t->duration_ms = ogg_last_granule_ms(f, rate);
    return true;
}

/* ---- WAV / RIFF INFO ---- */
static bool read_wav(vfs_file *f, track_t *t)
{
    uint8_t h[12], ck[8];
    uint32_t rate = 0, bpf = 0, data_len = 0;
    if (vfs_read(f, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return false;
    while (vfs_read(f, ck, 8) == 8) {
        uint32_t len = ck[4] | ck[5] << 8 | ck[6] << 16 | (uint32_t)ck[7] << 24;
        uint32_t at = vfs_tell(f);
        if (!memcmp(ck, "fmt ", 4) && len >= 16) {
            uint8_t fmt[16];
            if (vfs_read(f, fmt, 16) != 16) return false;
            rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16 | (uint32_t)fmt[7] << 24;
            bpf  = fmt[12] | fmt[13] << 8;
        } else if (!memcmp(ck, "data", 4)) {
            data_len = len;
        } else if (!memcmp(ck, "LIST", 4) && len >= 4) {
            uint8_t type[4];
            if (vfs_read(f, type, 4) == 4 && !memcmp(type, "INFO", 4)) {
                uint32_t p = 4;
                while (p + 8 <= len) {
                    uint8_t sh[8];
                    if (vfs_read(f, sh, 8) != 8) break;
                    uint32_t sl = sh[4] | sh[5] << 8 | sh[6] << 16 | (uint32_t)sh[7] << 24;
                    char v[96];
                    uint32_t keep = sl < sizeof v - 1 ? sl : sizeof v - 1;
                    if (vfs_read(f, v, (int)keep) != (int)keep) break;
                    v[keep] = 0;
                    static const char *map[][2] = {
                        { "INAM", "TITLE" }, { "IART", "ARTIST" }, { "IPRD", "ALBUM" },
                        { "IGNR", "GENRE" }, { "ITRK", "TRACKNUMBER" },
                        { "IPRT", "TRACKNUMBER" }, { "ICRD", "DATE" },
                    };
                    for (size_t m = 0; m < sizeof map / sizeof map[0]; m++)
                        if (!memcmp(sh, map[m][0], 4)) set_tag(t, map[m][1], v);
                    p += 8 + sl + (sl & 1);
                    if (!vfs_seek(f, at + p)) break;
                }
            }
        }
        if (!vfs_seek(f, at + len + (len & 1))) break;
    }
    if (rate && bpf) t->duration_ms = (uint32_t)((uint64_t)data_len * 1000 / ((uint64_t)rate * bpf));
    return rate != 0;
}

/* ---- fallbacks from the path: /Music/<Artist>/<Album>/<NN Title>.ext ---- */
static void path_component(const char *path, int from_end, char *dst, size_t cap)
{
    const char *end = path + strlen(path);
    for (int i = 0; i < from_end; i++) {
        while (end > path && end[-1] != '/') end--;
        if (end <= path) { dst[0] = 0; return; }
        end--;                                 /* skip '/' */
    }
    const char *b = end;
    while (b > path && b[-1] != '/') b--;
    size_t n = (size_t)(end - b);
    if (n >= cap) n = cap - 1;
    memcpy(dst, b, n);
    dst[n] = 0;
}

bool tags_read(const char *path, track_t *t)
{
    memset(t, 0, sizeof *t);
    copy_field(t->path, sizeof t->path, path);
    if (strlen(path) >= sizeof t->path) return false;     /* path too long */
    t->codec = (uint8_t)codec_from_path(path);

    vfs_file *f = vfs_open(path, VFS_READ);
    if (!f) return false;
    bool ok = t->codec == CODEC_VORBIS ? read_vorbis(f, t)
            : t->codec == CODEC_WAV    ? read_wav(f, t) : false;
    vfs_close(f);
    if (!ok) return false;

    if (!t->title[0]) {
        char name[96];
        path_component(path, 0, name, sizeof name);
        char *dot = strrchr(name, '.');
        if (dot) *dot = 0;
        const char *p = name;                     /* drop "01 " / "01 - " */
        if (isdigit((uint8_t)p[0])) {
            while (isdigit((uint8_t)*p)) p++;
            while (*p == ' ' || *p == '-' || *p == '.' || *p == '_') p++;
            if (!t->track) t->track = (uint16_t)atoi(name);
            if (!*p) p = name;
        }
        copy_field(t->title, sizeof t->title, p);
    }
    if (!t->album[0]) {
        path_component(path, 1, t->album, sizeof t->album);
        if (!t->album[0] || !strcasecmp(t->album, "Music")) strcpy(t->album, "Unknown Album");
    }
    if (!t->artist[0]) {
        char a[64];
        path_component(path, 2, a, sizeof a);
        bool ok_dir = a[0] && strcasecmp(a, "Music") && strcmp(t->album, "Unknown Album") != 0;
        copy_field(t->artist, sizeof t->artist, ok_dir ? a : "Unknown Artist");
    }
    if (!t->genre[0]) strcpy(t->genre, "Unknown");
    return true;
}
