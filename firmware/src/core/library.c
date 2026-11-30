#include "library.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "codec.h"
#include "config.h"

#define LIB_MAGIC   0x4C504D49u   /* "IMPL" */
#define LIB_VERSION 2

typedef struct {
    uint32_t magic, version, ntracks;
    uint32_t ngroups[GRP_COUNT];
} lib_hdr_t;

static lib_hdr_t hdr;
static bool      hdr_ok;

static const char *const idx_name[IDX_COUNT] = { "idx_title", "idx_artist", "idx_album", "idx_genre" };
static const char *const grp_name[GRP_COUNT] = { "grp_artist", "grp_artalb", "grp_album", "grp_genre" };

static void lib_path(char *out, const char *name)
{
    snprintf(out, 64, LIB_DIR "/%s.bin", name);
}

/* ------------------------------------------------------------------ */
/* Reading                                                             */
/* ------------------------------------------------------------------ */

bool lib_load(void)
{
    char p[64];
    lib_path(p, "lib");
    hdr_ok = false;
    vfs_file *f = vfs_open(p, VFS_READ);
    if (!f) return false;
    hdr_ok = vfs_read(f, &hdr, sizeof hdr) == sizeof hdr &&
             hdr.magic == LIB_MAGIC && hdr.version == LIB_VERSION;
    vfs_close(f);
    return hdr_ok;
}

bool     lib_valid(void)              { return hdr_ok; }
uint32_t lib_track_count(void)        { return hdr_ok ? hdr.ntracks : 0; }
uint32_t lib_group_count(int g)       { return hdr_ok ? hdr.ngroups[g] : 0; }

bool lib_open(lib_handle_t *h)
{
    char p[64];
    memset(h, 0, sizeof *h);
    if (!hdr_ok) return false;
    lib_path(p, "tracks");
    h->tracks = vfs_open(p, VFS_READ);
    for (int i = 0; i < IDX_COUNT; i++) { lib_path(p, idx_name[i]); h->idx[i] = vfs_open(p, VFS_READ); }
    for (int i = 0; i < GRP_COUNT; i++) { lib_path(p, grp_name[i]); h->grp[i] = vfs_open(p, VFS_READ); }
    bool ok = h->tracks != NULL;
    for (int i = 0; i < IDX_COUNT; i++) ok = ok && h->idx[i];
    for (int i = 0; i < GRP_COUNT; i++) ok = ok && h->grp[i];
    if (!ok) lib_close(h);
    return ok;
}

void lib_close(lib_handle_t *h)
{
    if (h->tracks) vfs_close(h->tracks);
    for (int i = 0; i < IDX_COUNT; i++) if (h->idx[i]) vfs_close(h->idx[i]);
    for (int i = 0; i < GRP_COUNT; i++) if (h->grp[i]) vfs_close(h->grp[i]);
    memset(h, 0, sizeof *h);
}

bool lib_get_track(lib_handle_t *h, uint16_t id, track_t *t)
{
    if (!h->tracks || id >= hdr.ntracks) return false;
    return vfs_seek(h->tracks, (uint32_t)id * sizeof *t) &&
           vfs_read(h->tracks, t, sizeof *t) == sizeof *t;
}

int lib_index_id(lib_handle_t *h, int idx, uint32_t pos)
{
    uint16_t id;
    if (!h->idx[idx] || pos >= hdr.ntracks) return -1;
    if (!vfs_seek(h->idx[idx], pos * 2) || vfs_read(h->idx[idx], &id, 2) != 2) return -1;
    return id;
}

bool lib_get_group(lib_handle_t *h, int g, uint32_t i, group_t *out)
{
    if (!h->grp[g] || i >= hdr.ngroups[g]) return false;
    return vfs_seek(h->grp[g], i * sizeof *out) &&
           vfs_read(h->grp[g], out, sizeof *out) == sizeof *out;
}

/* ------------------------------------------------------------------ */
/* Collation keys                                                      */
/* ------------------------------------------------------------------ */

#define SEP 0x01
typedef struct {
    char     key[122];
    uint16_t id;
    uint32_t aux;            /* hash of folded track artist */
} sortrec_t;
_Static_assert(sizeof(sortrec_t) == 128, "sortrec_t size");

/* Latin-1 U+00C0..U+00FF folded to base letters for sorting. */
static const char latin1_fold[] =
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYPY";

/* Appends a case/accent-folded copy of s; leading "The " is ignored so
 * "The Beatles" sorts under B, as on the original iPod. */
static int fold(char *dst, int cap, const char *s)
{
    int n = 0;
    if (!strncasecmp(s, "the ", 4) && s[4]) s += 4;
    while (*s && n < cap) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x80) {
            dst[n++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : (char)(c < 0x20 ? ' ' : c);
            s++;
        } else if ((c == 0xC3) && ((uint8_t)s[1] & 0xC0) == 0x80) {
            uint32_t cp = 0xC0 | ((uint8_t)s[1] & 0x3F);
            dst[n++] = latin1_fold[cp - 0xC0];
            s += 2;
        } else {
            dst[n++] = (char)c;          /* other UTF-8 bytes sort after Z */
            s++;
        }
    }
    return n;
}

static uint32_t fnv(const char *s)
{
    char buf[64];
    int n = fold(buf, sizeof buf, s);
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ (uint8_t)buf[i]) * 16777619u;
    return h;
}

typedef struct { char *p; int left; } kb_t;
static void kb_str(kb_t *k, const char *s, int maxlen)
{
    int cap = k->left < maxlen ? k->left : maxlen;
    int n = fold(k->p, cap, s);
    k->p += n; k->left -= n;
}
static void kb_sep(kb_t *k) { if (k->left > 0) { *k->p++ = SEP; k->left--; } }
static void kb_num(kb_t *k, unsigned disc, unsigned track)
{
    char t[16];
    int n = snprintf(t, sizeof t, "%03u%04u", disc % 1000, track % 10000);
    if (n > k->left) n = k->left;
    memcpy(k->p, t, n);
    k->p += n; k->left -= n;
}

static const char *display_artist(const track_t *t)
{
    return t->albumartist[0] ? t->albumartist : t->artist;
}

static void make_key(int idx, const track_t *t, sortrec_t *r)
{
    kb_t k = { r->key, sizeof r->key - 1 };
    switch (idx) {
    case IDX_TITLE:
        kb_str(&k, t->title, 60); kb_sep(&k);
        kb_str(&k, t->artist, 30); kb_sep(&k);
        kb_str(&k, t->album, 30);
        break;
    case IDX_ARTIST:     /* artist | album | disc+track | title */
        kb_str(&k, display_artist(t), 40); kb_sep(&k);
        kb_str(&k, t->album, 40); kb_sep(&k);
        kb_num(&k, t->disc, t->track); kb_sep(&k);
        kb_str(&k, t->title, 40);
        break;
    case IDX_ALBUM:      /* album | albumartist | disc+track | title */
        kb_str(&k, t->album, 50); kb_sep(&k);
        kb_str(&k, t->albumartist, 30); kb_sep(&k);
        kb_num(&k, t->disc, t->track); kb_sep(&k);
        kb_str(&k, t->title, 40);
        break;
    case IDX_GENRE:      /* genre | artist | album | disc+track */
        kb_str(&k, t->genre, 16); kb_sep(&k);
        kb_str(&k, display_artist(t), 40); kb_sep(&k);
        kb_str(&k, t->album, 40); kb_sep(&k);
        kb_num(&k, t->disc, t->track);
        break;
    }
    *k.p = 0;
    r->aux = fnv(t->artist);
}

/* Length of the key prefix covering the first `fields` fields. */
static int key_prefix(const char *key, int fields)
{
    int i = 0;
    for (; key[i]; i++)
        if (key[i] == SEP && --fields == 0) break;
    return i;
}

static int cmp_rec(const void *a, const void *b)
{
    int c = strcmp(((const sortrec_t *)a)->key, ((const sortrec_t *)b)->key);
    if (c) return c;
    return (int)((const sortrec_t *)a)->id - (int)((const sortrec_t *)b)->id;
}

/* ------------------------------------------------------------------ */
/* External merge sort                                                 */
/* ------------------------------------------------------------------ */

/* Sorts all tracks by index `idx`. Writes ids to idx_<n>.bin and the
 * sorted records to keys.tmp (consumed by the grouping pass). */
static bool ext_sort(int idx, sortrec_t *chunk, lib_progress_fn progress)
{
    char tp[64], rp[64], kp[64], ip[64];
    lib_path(tp, "tracks");
    lib_path(rp, "runs");
    lib_path(kp, "keys");
    lib_path(ip, idx_name[idx]);
    static const char *const phase[IDX_COUNT] = { "Sorting songs", "Sorting artists",
                                                  "Sorting albums", "Sorting genres" };
    uint32_t n = hdr.ntracks, nruns = 0;
    bool ok = false;
    vfs_file *runs = NULL, *keys = NULL, *ids = NULL, **rf = NULL;
    static track_t t;

    vfs_file *tf = vfs_open(tp, VFS_READ);
    if (!tf || !(runs = vfs_open(rp, VFS_WRITE))) goto out;

    /* Phase 1: sorted runs of LIB_SORT_CHUNK records. */
    for (uint32_t base = 0; base < n; base += LIB_SORT_CHUNK) {
        uint32_t m = n - base < LIB_SORT_CHUNK ? n - base : LIB_SORT_CHUNK;
        for (uint32_t i = 0; i < m; i++) {
            if (vfs_read(tf, &t, sizeof t) != sizeof t) goto out;
            make_key(idx, &t, &chunk[i]);
            chunk[i].id = (uint16_t)(base + i);
        }
        qsort(chunk, m, sizeof *chunk, cmp_rec);
        if (vfs_write(runs, chunk, (int)(m * sizeof *chunk)) != (int)(m * sizeof *chunk)) goto out;
        nruns++;
        if (progress) progress(phase[idx], "", base + m, n * 2);
    }
    vfs_close(runs);
    runs = NULL;
    vfs_close(tf);
    tf = NULL;

    /* Phase 2: k-way merge; each run has its own read handle. */
    if (!(keys = vfs_open(kp, VFS_WRITE)) || !(ids = vfs_open(ip, VFS_WRITE))) goto out;
    /* Merge state: per-run file handle, head record and remaining count. */
    if (!(rf = calloc(nruns ? nruns : 1, sizeof *rf + sizeof(sortrec_t) + sizeof(uint32_t))))
        goto out;
    sortrec_t *head = (sortrec_t *)(rf + nruns);
    uint32_t *left = (uint32_t *)(head + nruns);
    uint16_t *obuf = (uint16_t *)chunk;          /* chunk is free now */
    int on = 0;
    for (uint32_t r = 0; r < nruns; r++) {
        if (!(rf[r] = vfs_open(rp, VFS_READ))) goto out;
        uint32_t rstart = r * LIB_SORT_CHUNK;
        left[r] = n - rstart < LIB_SORT_CHUNK ? n - rstart : LIB_SORT_CHUNK;
        if (!vfs_seek(rf[r], rstart * sizeof *head) ||
            vfs_read(rf[r], &head[r], sizeof *head) != sizeof *head) goto out;
    }
    for (uint32_t out_n = 0; out_n < n; out_n++) {
        int best = -1;
        for (uint32_t r = 0; r < nruns; r++)
            if (left[r] && (best < 0 || cmp_rec(&head[r], &head[best]) < 0)) best = (int)r;
        if (best < 0) goto out;
        if (vfs_write(keys, &head[best], sizeof *head) != sizeof *head) goto out;
        obuf[on++] = head[best].id;
        if (on == 256) {
            if (vfs_write(ids, obuf, on * 2) != on * 2) goto out;
            on = 0;
        }
        if (--left[best] &&
            vfs_read(rf[best], &head[best], sizeof *head) != sizeof *head) goto out;
        if (progress && (out_n & 255) == 0) progress(phase[idx], "", n + out_n, n * 2);
    }
    if (on && vfs_write(ids, obuf, on * 2) != on * 2) goto out;
    ok = true;
out:
    if (rf) {
        for (uint32_t r = 0; r < nruns; r++) if (rf[r]) vfs_close(rf[r]);
        free(rf);
    }
    if (tf) vfs_close(tf);
    if (runs) vfs_close(runs);
    if (keys) vfs_close(keys);
    if (ids) vfs_close(ids);
    vfs_remove(rp);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Grouping pass over keys.tmp                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    vfs_file *f;
    group_t   g;
    char      key[122];
    int       keylen;
    uint32_t  n;
    bool      open;
} grouper_t;

static bool grp_close(grouper_t *gr, uint32_t pos)
{
    if (!gr->open) return true;
    gr->g.count = pos - gr->g.start;
    gr->open = false;
    gr->n++;
    return vfs_write(gr->f, &gr->g, sizeof gr->g) == sizeof gr->g;
}

/* Returns true if rec starts a new group (prefix of `fields` changed). */
static bool grp_changed(grouper_t *gr, const sortrec_t *r, int fields)
{
    int len = key_prefix(r->key, fields);
    if (gr->open && len == gr->keylen && !memcmp(gr->key, r->key, len)) return false;
    memcpy(gr->key, r->key, len);
    gr->keylen = len;
    return true;
}

static void copy_name(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) { n = cap - 1; while (n && ((uint8_t)src[n] & 0xC0) == 0x80) n--; }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static bool build_groups(int idx, lib_progress_fn progress)
{
    char kp[64], p[64], tp[64];
    lib_path(kp, "keys");
    lib_path(tp, "tracks");
    grouper_t a = { 0 }, b = { 0 };     /* a: primary groups, b: sub groups */
    int ga, gb = -1;
    switch (idx) {
    case IDX_ARTIST: ga = GRP_ARTIST; gb = GRP_ARTALB; break;
    case IDX_ALBUM:  ga = GRP_ALBUM; break;
    case IDX_GENRE:  ga = GRP_GENRE; break;
    default: return true;
    }
    bool ok = false;
    static track_t t;
    static sortrec_t rec;
    uint32_t album_aux = 0;
    bool various = false;

    vfs_file *kf = vfs_open(kp, VFS_READ), *tf = vfs_open(tp, VFS_READ);
    lib_path(p, grp_name[ga]);
    a.f = vfs_open(p, VFS_WRITE);
    if (gb >= 0) { lib_path(p, grp_name[gb]); b.f = vfs_open(p, VFS_WRITE); }
    if (!kf || !tf || !a.f || (gb >= 0 && !b.f)) goto out;

    for (uint32_t pos = 0; pos < hdr.ntracks; pos++) {
        if (vfs_read(kf, &rec, sizeof rec) != sizeof rec) goto out;
        /* Album groups are keyed by album + album artist (2 fields). */
        bool new_a = grp_changed(&a, &rec, idx == IDX_ALBUM ? 2 : 1);
        bool new_b = gb >= 0 && (grp_changed(&b, &rec, 2) || new_a);
        if (new_a || new_b) {
            if (!vfs_seek(tf, (uint32_t)rec.id * sizeof t) ||
                vfs_read(tf, &t, sizeof t) != sizeof t) goto out;
        }
        if (new_b) {
            if (!grp_close(&b, pos)) goto out;
            memset(&b.g, 0, sizeof b.g);
            b.g.start = pos;
            copy_name(b.g.name, sizeof b.g.name, t.album);
            copy_name(b.g.name2, sizeof b.g.name2, display_artist(&t));
            b.open = true;
        }
        if (new_a) {
            if (!grp_close(&a, pos)) goto out;
            memset(&a.g, 0, sizeof a.g);
            a.g.start = pos;
            a.g.sub_first = b.n;                  /* index of the open sub-group */
            switch (idx) {
            case IDX_ARTIST: copy_name(a.g.name, sizeof a.g.name, display_artist(&t)); break;
            case IDX_ALBUM:
                copy_name(a.g.name, sizeof a.g.name, t.album);
                copy_name(a.g.name2, sizeof a.g.name2, display_artist(&t));
                album_aux = rec.aux;
                various = false;
                break;
            case IDX_GENRE:  copy_name(a.g.name, sizeof a.g.name, t.genre); break;
            }
            a.open = true;
        } else if (idx == IDX_ALBUM && !various && rec.aux != album_aux) {
            various = true;
            if (!t.albumartist[0]) strcpy(a.g.name2, "Various Artists");
        }
        if (gb >= 0) a.g.sub_count = b.n + 1 - a.g.sub_first;
        if (progress && (pos & 255) == 0) progress("Building index", "", pos, hdr.ntracks);
    }
    if (!grp_close(&b, hdr.ntracks) || !grp_close(&a, hdr.ntracks)) goto out;
    hdr.ngroups[ga] = a.n;
    if (gb >= 0) hdr.ngroups[gb] = b.n;
    ok = true;
out:
    if (kf) vfs_close(kf);
    if (tf) vfs_close(tf);
    if (a.f) vfs_close(a.f);
    if (b.f) vfs_close(b.f);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Directory walk                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    vfs_file       *out;
    lib_progress_fn progress;
    uint32_t        count;
    track_t         t;
    char            path[256];
} scan_t;

static bool skip_name(const vfs_dirent *e)
{
    return e->name[0] == '.' || e->hidden ||
           !strcmp(e->name, "System Volume Information") ||
           !strcmp(e->name, "$RECYCLE.BIN");
}

static bool walk(scan_t *s, int depth)
{
    vfs_dir *d = vfs_opendir(s->path[0] ? s->path : "/");
    if (!d) return true;                         /* unreadable: skip */
    vfs_dirent e;
    size_t base = strlen(s->path);
    bool ok = true;
    while (ok && vfs_readdir(d, &e)) {
        if (skip_name(&e)) continue;
        if (base + 1 + strlen(e.name) >= sizeof s->path) continue;
        s->path[base] = '/';
        strcpy(s->path + base + 1, e.name);
        if (e.is_dir) {
            if (depth < LIB_SCAN_MAX_DEPTH) ok = walk(s, depth + 1);
        } else if (codec_from_path(e.name) != CODEC_NONE && s->count < LIB_MAX_TRACKS) {
            if (s->progress) s->progress("Scanning", e.name, s->count, 0);
            if (tags_read(s->path, &s->t)) {
                if (vfs_write(s->out, &s->t, sizeof s->t) != sizeof s->t) ok = false;
                s->count++;
            }
        }
        s->path[base] = 0;
    }
    vfs_closedir(d);
    return ok;
}

bool lib_scan(lib_progress_fn progress)
{
    char p[64];
    bool ok = false;
    sortrec_t *chunk = NULL;

    vfs_mkdir(LIB_DIR);
    lib_path(p, "lib");
    vfs_remove(p);                    /* invalidate until rebuild completes */
    hdr_ok = false;
    memset(&hdr, 0, sizeof hdr);

    scan_t *s = calloc(1, sizeof *s);
    if (!s) return false;
    s->progress = progress;
    lib_path(p, "tracks");
    if (!(s->out = vfs_open(p, VFS_WRITE))) goto out;
    bool walked = walk(s, 0);
    vfs_close(s->out);
    if (!walked) goto out;
    hdr.ntracks = s->count;

    if (!(chunk = malloc(LIB_SORT_CHUNK * sizeof *chunk))) goto out;
    for (int i = 0; i < IDX_COUNT; i++) {
        if (!ext_sort(i, chunk, progress)) goto out;
        if (!build_groups(i, progress)) goto out;
    }
    lib_path(p, "keys");
    vfs_remove(p);

    hdr.magic = LIB_MAGIC;
    hdr.version = LIB_VERSION;
    lib_path(p, "lib");
    vfs_file *f = vfs_open(p, VFS_WRITE);
    if (!f) goto out;
    ok = vfs_write(f, &hdr, sizeof hdr) == sizeof hdr;
    vfs_close(f);
    hdr_ok = ok;
out:
    free(chunk);
    free(s);
    return ok;
}
