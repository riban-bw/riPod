/* Lightweight metadata readers: Vorbis comments, RIFF INFO, FLAC and ID3.
 * These never allocate: tags can hold megabytes of embedded cover art, so
 * the parsers stream them and only keep the first bytes of each field. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "codec.h"
#include "library.h"
#include "stream.h"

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

/* ---- FLAC: STREAMINFO and VORBIS_COMMENT blocks ---- */
static uint32_t rd_le32(brd_t *r, bool *ok)
{
    uint8_t b[4];
    if (!brd_read(r, b, 4)) { *ok = false; return 0; }
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

static bool read_flac(vfs_file *f, track_t *t)
{
    brd_t r = { .f = f };
    uint8_t h[4];
    if (!brd_read(&r, h, 4) || memcmp(h, "fLaC", 4)) return false;
    bool last = false, have_info = false;
    while (!last) {
        uint8_t bh[4];
        if (!brd_read(&r, bh, 4)) break;
        last = bh[0] & 0x80;
        uint32_t len = (uint32_t)bh[1] << 16 | bh[2] << 8 | bh[3];
        int type = bh[0] & 0x7F;
        if (type == 0 && len >= 18) {                       /* STREAMINFO */
            uint8_t si[18];
            if (!brd_read(&r, si, 18)) return false;
            uint32_t rate = (uint32_t)si[10] << 12 | si[11] << 4 | si[12] >> 4;
            uint64_t total = (uint64_t)(si[13] & 0x0F) << 32 |
                             ((uint32_t)si[14] << 24 | si[15] << 16 | si[16] << 8 | si[17]);
            if (rate) t->duration_ms = (uint32_t)(total * 1000 / rate);
            have_info = rate != 0;
            if (!brd_skip(&r, len - 18)) return have_info;
        } else if (type == 4) {                             /* VORBIS_COMMENT */
            bool ok = true;
            uint32_t vlen = rd_le32(&r, &ok);
            if (!ok || !brd_skip(&r, vlen)) return have_info;
            uint32_t count = rd_le32(&r, &ok), used = 8 + vlen;
            char field[160];
            for (uint32_t i = 0; ok && i < count && i < 1000; i++) {
                uint32_t fl = rd_le32(&r, &ok);
                if (!ok) break;
                uint32_t keep = fl < sizeof field - 1 ? fl : sizeof field - 1;
                if (!brd_read(&r, (uint8_t *)field, (int)keep) || !brd_skip(&r, fl - keep)) { ok = false; break; }
                field[keep] = 0;
                used += 4 + fl;
                char *eq = strchr(field, '=');
                if (eq) { *eq = 0; set_tag(t, field, eq + 1); }
            }
            if (!ok || used > len || !brd_skip(&r, len - used)) return have_info;
        } else if (!brd_skip(&r, len)) {
            break;
        }
    }
    return have_info;
}

/* ---- MP3: ID3v2 (2.2-2.4), else ID3v1; duration from the frames ---- */

/* Appends code point u to out as UTF-8. */
static size_t put_utf8(char *out, size_t o, size_t cap, uint32_t u)
{
    char b[4];
    int n = u < 0x80 ? (b[0] = (char)u, 1)
          : u < 0x800 ? (b[0] = (char)(0xC0 | u >> 6), b[1] = (char)(0x80 | (u & 0x3F)), 2)
          : u < 0x10000 ? (b[0] = (char)(0xE0 | u >> 12), b[1] = (char)(0x80 | ((u >> 6) & 0x3F)),
                           b[2] = (char)(0x80 | (u & 0x3F)), 3)
          : (b[0] = (char)(0xF0 | u >> 18), b[1] = (char)(0x80 | ((u >> 12) & 0x3F)),
             b[2] = (char)(0x80 | ((u >> 6) & 0x3F)), b[3] = (char)(0x80 | (u & 0x3F)), 4);
    if (o + (size_t)n >= cap) return o;
    memcpy(out + o, b, (size_t)n);
    return o + (size_t)n;
}

/* An ID3 text frame (encoding byte first) to UTF-8; the first string only. */
static void id3_text(const uint8_t *d, uint32_t n, char *out, size_t cap)
{
    size_t o = 0;
    if (!n) { out[0] = 0; return; }
    int enc = d[0];
    d++; n--;
    if (enc == 1 || enc == 2) {                         /* UTF-16 */
        bool be = enc == 2;
        if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) {
            be = d[0] == 0xFE;
            d += 2; n -= 2;
        }
        for (uint32_t i = 0; i + 1 < n; i += 2) {
            uint32_t u = be ? (uint32_t)(d[i] << 8 | d[i + 1]) : (uint32_t)(d[i + 1] << 8 | d[i]);
            if (!u) break;
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
                uint32_t lo = be ? (uint32_t)(d[i + 2] << 8 | d[i + 3]) : (uint32_t)(d[i + 3] << 8 | d[i + 2]);
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                i += 2;
            }
            o = put_utf8(out, o, cap, u);
        }
    } else {
        for (uint32_t i = 0; i < n && d[i]; i++)        /* 0: Latin-1, 3: UTF-8 */
            o = enc == 3 ? (o + 1 < cap ? (out[o] = (char)d[i], o + 1) : o) : put_utf8(out, o, cap, d[i]);
    }
    out[o] = 0;
}

static bool read_id3v2(vfs_file *f, track_t *t)
{
    brd_t r = { .f = f };
    uint8_t h[10];
    if (!brd_read(&r, h, 10) || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return false;
    int ver = h[3];
    uint32_t size = (h[6] & 0x7F) << 21 | (h[7] & 0x7F) << 14 | (h[8] & 0x7F) << 7 | (h[9] & 0x7F);
    uint32_t pos = 0;
    if (h[5] & 0x40) {                                  /* extended header */
        uint8_t e[4];
        if (!brd_read(&r, e, 4)) return false;
        uint32_t el = ver == 4
            ? (uint32_t)((e[0] & 0x7F) << 21 | (e[1] & 0x7F) << 14 | (e[2] & 0x7F) << 7 | (e[3] & 0x7F)) - 4u
            : (uint32_t)(e[0] << 24 | e[1] << 16 | e[2] << 8 | e[3]);
        if (!brd_skip(&r, el)) return false;
        pos = 4 + el;
    }
    static const char *const map[][3] = {               /* v2.3/4, v2.2, key */
        { "TIT2", "TT2", "TITLE" }, { "TPE1", "TP1", "ARTIST" }, { "TALB", "TAL", "ALBUM" },
        { "TPE2", "TP2", "ALBUMARTIST" }, { "TCON", "TCO", "GENRE" },
        { "TRCK", "TRK", "TRACKNUMBER" }, { "TPOS", "TPA", "DISCNUMBER" },
        { "TYER", "TYE", "DATE" }, { "TDRC", "", "DATE" },
    };
    int hl = ver == 2 ? 6 : 10;
    while (pos + (uint32_t)hl <= size) {
        uint8_t fh[10];
        if (!brd_read(&r, fh, hl)) break;
        pos += (uint32_t)hl;
        if (!fh[0]) break;                              /* padding */
        char id[5] = { 0 };
        memcpy(id, fh, ver == 2 ? 3 : 4);
        uint32_t fl = ver == 2 ? (uint32_t)(fh[3] << 16 | fh[4] << 8 | fh[5])
                    : ver == 3 ? (uint32_t)(fh[4] << 24 | fh[5] << 16 | fh[6] << 8 | fh[7])
                    : (uint32_t)((fh[4] & 0x7F) << 21 | (fh[5] & 0x7F) << 14 | (fh[6] & 0x7F) << 7 | (fh[7] & 0x7F));
        if (fl > size - pos) break;
        const char *key = NULL;
        for (size_t m = 0; m < sizeof map / sizeof map[0]; m++)
            if (!strcmp(id, map[m][ver == 2 ? 1 : 0])) key = map[m][2];
        bool flagged = ver > 2 && (fh[9] & 0x0C);       /* compressed/encrypted */
        if (key && !flagged) {
            uint8_t d[200];
            uint32_t keep = fl < sizeof d ? fl : sizeof d;
            if (!brd_read(&r, d, (int)keep) || !brd_skip(&r, fl - keep)) break;
            char v[160];
            id3_text(d, keep, v, sizeof v);
            const char *val = v;
            if (!strcmp(key, "GENRE") && v[0] == '(') {  /* "(17)Rock" -> "Rock" */
                const char *e = strchr(v, ')');
                if (e && e[1]) val = e + 1;
            }
            set_tag(t, key, val);
        } else if (!brd_skip(&r, fl)) {
            break;
        }
        pos += fl;
    }
    return true;
}

static void read_id3v1(vfs_file *f, track_t *t)
{
    uint8_t b[128];
    uint32_t size = vfs_size(f);
    if (size < 128 || !vfs_seek(f, size - 128) || vfs_read(f, b, 128) != 128 || memcmp(b, "TAG", 3))
        return;
    static const struct { int off, len; const char *key; } fl[] = {
        { 3, 30, "TITLE" }, { 33, 30, "ARTIST" }, { 63, 30, "ALBUM" }, { 93, 4, "DATE" },
    };
    for (size_t i = 0; i < sizeof fl / sizeof fl[0]; i++) {
        uint8_t raw[32] = { 0 };                        /* encoding 0 + text */
        memcpy(raw + 1, b + fl[i].off, (size_t)fl[i].len);
        int n = fl[i].len;
        while (n && (raw[n] == ' ' || raw[n] == 0)) n--;
        char v[96];
        id3_text(raw, (uint32_t)n + 1, v, sizeof v);
        bool have = (!strcmp(fl[i].key, "TITLE") && t->title[0]) ||
                    (!strcmp(fl[i].key, "ARTIST") && t->artist[0]) ||
                    (!strcmp(fl[i].key, "ALBUM") && t->album[0]) ||
                    (!strcmp(fl[i].key, "DATE") && t->year);
        if (!have) set_tag(t, fl[i].key, v);
    }
    if (!b[125] && b[126] && !t->track) t->track = b[126];
}

static bool read_mp3(const char *path, vfs_file *f, track_t *t)
{
    read_id3v2(f, t);
    read_id3v1(f, t);
    stream_t *s = stream_open(path);
    if (!s) return false;
    mp3_info_t mi;
    bool ok = mp3_probe(s, &mi);
    stream_close(s);
    if (ok) t->duration_ms = mi.length_ms;
    return ok;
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
            : t->codec == CODEC_WAV    ? read_wav(f, t)
            : t->codec == CODEC_FLAC   ? read_flac(f, t)
            : t->codec == CODEC_MP3    ? read_mp3(path, f, t) : false;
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
