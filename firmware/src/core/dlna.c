/* DLNA / UPnP ContentDirectory client. See dlna.h.
 *
 * Browse replies are SOAP: a DIDL-Lite document, XML-escaped, inside
 * <Result>. They are parsed as they arrive, one byte at a time, in three
 * layers: the SOAP envelope (soap_*), the escaping inside <Result>
 * (unescape), and the DIDL-Lite elements (didl_*). Each finished <item> or
 * <container> becomes a track_t record written to the level file. */
#include "dlna.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "codec.h"
#include "config.h"
#include "http.h"
#include "vfs.h"

#define PAGE        50                  /* items per Browse request */
#define DESC_MAX    (16 * 1024)

/* ---- small helpers ---- */

/* Decodes XML entities in place. */
static void xml_unescape(char *s)
{
    char *o = s;
    while (*s) {
        if (*s != '&') { *o++ = *s++; continue; }
        char *e = strchr(s, ';');
        if (!e || e - s > 10) { *o++ = *s++; continue; }
        uint32_t u = 0;
        int len = (int)(e - s) + 1;
        if (!strncmp(s, "&amp;", 5)) u = '&';
        else if (!strncmp(s, "&lt;", 4)) u = '<';
        else if (!strncmp(s, "&gt;", 4)) u = '>';
        else if (!strncmp(s, "&quot;", 6)) u = '"';
        else if (!strncmp(s, "&apos;", 6)) u = '\'';
        else if (s[1] == '#') u = s[2] == 'x' ? (uint32_t)strtoul(s + 3, NULL, 16) : (uint32_t)strtoul(s + 2, NULL, 10);
        if (!u) { *o++ = *s++; continue; }
        if (u < 0x80) *o++ = (char)u;
        else if (u < 0x800) { *o++ = (char)(0xC0 | u >> 6); *o++ = (char)(0x80 | (u & 0x3F)); }
        else if (u < 0x10000) { *o++ = (char)(0xE0 | u >> 12); *o++ = (char)(0x80 | ((u >> 6) & 0x3F)); *o++ = (char)(0x80 | (u & 0x3F)); }
        else { *o++ = (char)(0xF0 | u >> 18); *o++ = (char)(0x80 | ((u >> 12) & 0x3F)); *o++ = (char)(0x80 | ((u >> 6) & 0x3F)); *o++ = (char)(0x80 | (u & 0x3F)); }
        s += len;
    }
    *o = 0;
}

/* Escapes s for use as XML text. */
static void xml_escape(const char *s, char *out, int n)
{
    int o = 0;
    for (; *s && o < n - 7; s++) {
        const char *r = *s == '&' ? "&amp;" : *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : NULL;
        if (r) { strcpy(out + o, r); o += (int)strlen(r); }
        else out[o++] = *s;
    }
    out[o] = 0;
}

/* Text of the first <name>...</name> (any namespace prefix) in [s, end). */
static bool xml_text(const char *s, const char *end, const char *name, char *out, int n)
{
    size_t nl = strlen(name);
    for (const char *p = s; p && p < end; p = strchr(p + 1, '<')) {
        if (*p != '<' || p[1] == '/') continue;
        const char *q = p + 1, *colon = NULL;
        while (q < end && *q != '>' && *q != ' ' && *q != '/') { if (*q == ':') colon = q; q++; }
        const char *nm = colon ? colon + 1 : p + 1;
        if ((size_t)(q - nm) != nl || strncmp(nm, name, nl)) continue;
        const char *v = strchr(q, '>');
        if (!v || v >= end) return false;
        v++;
        const char *e = strchr(v, '<');
        if (!e || e > end) return false;
        int k = (int)(e - v) < n - 1 ? (int)(e - v) : n - 1;
        memcpy(out, v, (size_t)k);
        out[k] = 0;
        xml_unescape(out);
        while (k && (out[k - 1] == ' ' || out[k - 1] == '\n' || out[k - 1] == '\r' || out[k - 1] == '\t')) out[--k] = 0;
        char *t = out;
        while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') t++;
        if (t != out) memmove(out, t, strlen(t) + 1);
        return true;
    }
    return false;
}

static void level_path(char *b, int n, int level) { snprintf(b, (size_t)n, DLNA_DIR "/l%d.bin", level); }
static void queue_path(char *b, int n, int q)     { snprintf(b, (size_t)n, DLNA_DIR "/q%d.bin", q); }

/* ---- discovery ---- */

bool dlna_parse_ssdp(const char *reply, int len, char *location, int n)
{
    for (const char *p = reply; p && p < reply + len; ) {
        const char *e = memchr(p, '\n', (size_t)(reply + len - p));
        int ll = (int)((e ? e : reply + len) - p);
        if (ll > 9 && !strncasecmp(p, "LOCATION:", 9)) {
            const char *v = p + 9;
            while (*v == ' ') v++;
            int k = (int)(p + ll - v);
            while (k && (v[k - 1] == '\r' || v[k - 1] == ' ')) k--;
            if (k <= 0 || k >= n) return false;
            memcpy(location, v, (size_t)k);
            location[k] = 0;
            return !strncasecmp(location, "http://", 7);
        }
        p = e ? e + 1 : NULL;
    }
    return false;
}

bool dlna_parse_description(const char *xml, const char *location, dlna_server_t *out)
{
    const char *end = xml + strlen(xml);
    char base[160] = "";
    if (!xml_text(xml, end, "URLBase", base, sizeof base) || !base[0])
        snprintf(base, sizeof base, "%s", location);
    if (!xml_text(xml, end, "friendlyName", out->name, sizeof out->name)) strcpy(out->name, "Media Server");
    for (const char *s = strstr(xml, "<service>"); s; s = strstr(s + 1, "<service>")) {
        const char *se = strstr(s, "</service>");
        if (!se) break;
        char type[96], ctl[160];
        if (xml_text(s, se, "serviceType", type, sizeof type) && strstr(type, ":ContentDirectory:") &&
            xml_text(s, se, "controlURL", ctl, sizeof ctl)) {
            url_join(base, ctl, out->control, sizeof out->control);
            return true;
        }
    }
    return false;
}

typedef struct { char loc[DLNA_MAX_SERVERS][160]; int n; } found_t;

static void on_reply(const char *reply, int len, void *arg)
{
    found_t *f = arg;
    char loc[160];
    if (f->n >= DLNA_MAX_SERVERS || !dlna_parse_ssdp(reply, len, loc, sizeof loc)) return;
    for (int i = 0; i < f->n; i++) if (!strcmp(f->loc[i], loc)) return;
    strcpy(f->loc[f->n++], loc);
}

int dlna_discover(dlna_server_t *out, int max, uint32_t ms)
{
    static const char msg[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n"
        "MX: 2\r\nST: urn:schemas-upnp-org:service:ContentDirectory:1\r\n"
        "USER-AGENT: riPod/1.0 UPnP/1.0 DLNADOC/1.50\r\n\r\n";
    found_t *f = calloc(1, sizeof *f);
    char *doc = malloc(DESC_MAX + 1);
    int n = 0;
    if (!f || !doc) goto done;
    net_ssdp(msg, ms, on_reply, f);
    for (int i = 0; i < f->n && n < max; i++) {
        http_t h;
        if (!http_open(&h, "GET", f->loc[i], NULL, NULL, 0, 4096)) continue;
        int len = 0, r;
        while (h.status == 200 && len < DESC_MAX && (r = http_read(&h, doc + len, DESC_MAX - len)) > 0) len += r;
        int status = h.status;
        http_close(&h);
        doc[len] = 0;
        if (status != 200 || !dlna_parse_description(doc, f->loc[i], &out[n])) continue;
        bool dup = false;                      /* one device can answer twice */
        for (int k = 0; k < n; k++) if (!strcmp(out[k].control, out[n].control)) dup = true;
        if (!dup) n++;
    }
done:
    free(f);
    free(doc);
    return n;
}

/* ---- Browse reply parser ---- */

typedef struct {
    /* SOAP layer */
    int      soap_state;                /* 0 text, 1 in tag */
    char     tag[48];
    int      tag_len;
    char     num[16];
    int      num_len;
    int      num_field;                 /* 1 NumberReturned, 2 TotalMatches */
    uint32_t returned, total;
    bool     in_result, cdata;
    int      cdata_end;                 /* chars of "]]>" matched */
    /* unescape layer */
    char     ent[12];
    int      ent_len;
    /* DIDL layer */
    bool     d_tag;
    char     d_buf[768];
    int      d_len;
    char     text[256];
    int      text_len;
    bool     in_obj, is_container;
    track_t  rec;
    char     res_mime[48];
    char     res_dur[24];
    /* output */
    vfs_file *out;
    uint32_t written;
    bool     full;
} bp_t;

static void attr(const char *tag, const char *name, char *out, int n)
{
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = tag; (p = strstr(p, name)); p += nl) {
        if (p == tag || (p[-1] != ' ' && p[-1] != '\t' && p[-1] != '\n')) continue;
        const char *q = p + nl;
        while (*q == ' ') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ') q++;
        char quote = *q;
        if (quote != '"' && quote != '\'') continue;
        const char *e = strchr(++q, quote);
        if (!e) return;
        int k = (int)(e - q) < n - 1 ? (int)(e - q) : n - 1;
        memcpy(out, q, (size_t)k);
        out[k] = 0;
        xml_unescape(out);
        return;
    }
}

static uint32_t parse_duration(const char *d)      /* "H:MM:SS.fff" */
{
    unsigned h = 0, m = 0, s = 0, f = 0;
    char frac[8] = "";
    if (sscanf(d, "%u:%u:%u.%7s", &h, &m, &s, frac) < 3) return 0;
    if (frac[0]) { f = (unsigned)atoi(frac); for (size_t i = strlen(frac); i < 3; i++) f *= 10; while (f >= 1000) f /= 10; }
    return ((h * 60 + m) * 60 + s) * 1000 + f;
}

static void copy_text(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) { n = cap - 1; while (n && ((uint8_t)src[n] & 0xC0) == 0x80) n--; }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void emit(bp_t *b)
{
    if (b->full) return;
    if (!b->is_container && b->rec.codec == CODEC_NONE) return;   /* can't play it */
    if (!b->rec.title[0]) strcpy(b->rec.title, "Untitled");
    if (vfs_write(b->out, &b->rec, sizeof b->rec) != sizeof b->rec) { b->full = true; return; }
    if (++b->written >= DLNA_MAX_ITEMS) b->full = true;
}

/* A complete DIDL tag (without < >) in b->d_buf. */
static void didl_tag(bp_t *b)
{
    char *t = b->d_buf;
    if (t[0] == '?' || t[0] == '!') return;
    bool close = t[0] == '/';
    if (close) t++;
    char name[32];
    int k = 0;
    while (t[k] && t[k] != ' ' && t[k] != '/' && t[k] != '\t' && t[k] != '\n' && k < 31) { name[k] = t[k]; k++; }
    name[k] = 0;
    const char *nm = strchr(name, ':') ? strchr(name, ':') + 1 : name;
    bool self_close = b->d_len > 0 && b->d_buf[b->d_len - 1] == '/';

    if (!close) {
        b->text_len = 0;
        if (!strcmp(nm, "item") || !strcmp(nm, "container")) {
            memset(&b->rec, 0, sizeof b->rec);
            b->in_obj = true;
            b->is_container = !strcmp(nm, "container");
            if (b->is_container) {
                char id[sizeof b->rec.path];
                attr(t, "id", id, sizeof id);
                copy_text(b->rec.path, sizeof b->rec.path, id);
            }
            if (self_close) { emit(b); b->in_obj = false; }
        } else if (!strcmp(nm, "res")) {
            char pi[160];
            attr(t, "protocolInfo", pi, sizeof pi);
            /* "http-get:*:audio/mpeg:DLNA.ORG_PN=MP3" -> "audio/mpeg" */
            const char *a = strchr(pi, ':'), *bb = a ? strchr(a + 1, ':') : NULL;
            b->res_mime[0] = 0;
            if (bb && !strncmp(pi, "http-get", 8)) {
                const char *e = strchr(bb + 1, ':');
                int ml = e ? (int)(e - bb - 1) : (int)strlen(bb + 1);
                if (ml > (int)sizeof b->res_mime - 1) ml = (int)sizeof b->res_mime - 1;
                memcpy(b->res_mime, bb + 1, (size_t)ml);
                b->res_mime[ml] = 0;
            }
            attr(t, "duration", b->res_dur, sizeof b->res_dur);
        }
        return;
    }
    if (!b->in_obj) return;
    b->text[b->text_len] = 0;
    xml_unescape(b->text);
    track_t *r = &b->rec;
    if (!strcmp(nm, "item") || !strcmp(nm, "container")) {
        emit(b);
        b->in_obj = false;
    } else if (!strcmp(nm, "title")) {
        copy_text(r->title, sizeof r->title, b->text);
    } else if (!strcmp(nm, "artist") || (!strcmp(nm, "creator") && !r->artist[0])) {
        copy_text(r->artist, sizeof r->artist, b->text);
    } else if (!strcmp(nm, "album")) {
        copy_text(r->album, sizeof r->album, b->text);
    } else if (!strcmp(nm, "genre")) {
        copy_text(r->genre, sizeof r->genre, b->text);
    } else if (!strcmp(nm, "originalTrackNumber")) {
        r->track = (uint16_t)atoi(b->text);
    } else if (!strcmp(nm, "res") && !b->is_container && r->codec == CODEC_NONE) {
        codec_id_t c = codec_from_mime(b->res_mime);
        if (c != CODEC_NONE && !strncasecmp(b->text, "http://", 7) && strlen(b->text) < sizeof r->path) {
            strcpy(r->path, b->text);
            r->codec = (uint8_t)c;
            r->duration_ms = parse_duration(b->res_dur);
        }
    }
}

static void didl_char(bp_t *b, char ch)
{
    if (b->d_tag) {
        if (ch == '>') {
            b->d_buf[b->d_len] = 0;
            b->d_tag = false;
            didl_tag(b);
            b->text_len = 0;
        } else if (b->d_len < (int)sizeof b->d_buf - 1) {
            b->d_buf[b->d_len++] = ch;
        }
    } else if (ch == '<') {
        b->d_tag = true;
        b->d_len = 0;
    } else if (b->text_len < (int)sizeof b->text - 1) {
        b->text[b->text_len++] = ch;
    }
}

/* Escaped DIDL text from inside <Result>: undo one level of escaping.
 * (Text inside DIDL is escaped again; didl_tag() undoes that.) */
static void unescape_char(bp_t *b, char ch)
{
    if (b->ent_len) {
        b->ent[b->ent_len++] = ch;
        if (ch == ';' || b->ent_len >= (int)sizeof b->ent - 1) {
            b->ent[b->ent_len] = 0;
            char tmp[12];
            strcpy(tmp, b->ent);
            xml_unescape(tmp);
            for (char *p = tmp; *p; p++) didl_char(b, *p);
            b->ent_len = 0;
        }
        return;
    }
    if (ch == '&') { b->ent[0] = '&'; b->ent_len = 1; return; }
    didl_char(b, ch);
}

/* The SOAP envelope, raw. */
static void soap_char(bp_t *b, char ch)
{
    if (b->cdata) {                     /* <Result><![CDATA[ raw DIDL ]]> */
        static const char end[] = "]]>";
        if (ch == end[b->cdata_end]) {
            if (++b->cdata_end == 3) { b->cdata = false; b->cdata_end = 0; }
            return;
        }
        for (int i = 0; i < b->cdata_end; i++) didl_char(b, end[i]);
        b->cdata_end = ch == ']' ? 1 : 0;
        if (!b->cdata_end) didl_char(b, ch);
        return;
    }
    if (b->soap_state == 0) {
        if (ch == '<') {
            b->soap_state = 1;
            b->tag_len = 0;
            if (b->num_field) {
                b->num[b->num_len] = 0;
                uint32_t v = (uint32_t)strtoul(b->num, NULL, 10);
                if (b->num_field == 1) b->returned = v; else b->total = v;
                b->num_field = 0;
            }
        } else if (b->in_result) {
            unescape_char(b, ch);
        } else if (b->num_field && b->num_len < (int)sizeof b->num - 1) {
            b->num[b->num_len++] = ch;
        }
        return;
    }
    if (ch != '>') {
        if (b->tag_len < (int)sizeof b->tag - 1) b->tag[b->tag_len++] = ch;
        if (b->in_result && b->tag_len == 8 && !memcmp(b->tag, "![CDATA[", 8)) {
            b->cdata = true;
            b->soap_state = 0;
        }
        return;
    }
    b->tag[b->tag_len] = 0;
    b->soap_state = 0;
    char *t = b->tag;
    bool close = *t == '/';
    if (close) t++;
    char *sp = strpbrk(t, " \t\n/");
    if (sp) *sp = 0;
    const char *nm = strchr(t, ':') ? strchr(t, ':') + 1 : t;
    if (!strcmp(nm, "Result")) b->in_result = !close;
    else if (!close && !strcmp(nm, "NumberReturned")) { b->num_field = 1; b->num_len = 0; }
    else if (!close && !strcmp(nm, "TotalMatches")) { b->num_field = 2; b->num_len = 0; }
}

static bool browse_page(const dlna_server_t *srv, const char *id, uint32_t start, bp_t *b)
{
    char eid[256], body[1024];
    xml_escape(id, eid, sizeof eid);
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
             "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
             "<u:Browse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">"
             "<ObjectID>%s</ObjectID><BrowseFlag>BrowseDirectChildren</BrowseFlag>"
             "<Filter>*</Filter><StartingIndex>%lu</StartingIndex>"
             "<RequestedCount>%d</RequestedCount><SortCriteria></SortCriteria>"
             "</u:Browse></s:Body></s:Envelope>", eid, (unsigned long)start, PAGE);
    static const char hdrs[] =
        "Content-Type: text/xml; charset=\"utf-8\"\r\n"
        "SOAPACTION: \"urn:schemas-upnp-org:service:ContentDirectory:1#Browse\"\r\n";
    http_t h;
    if (!http_open(&h, "POST", srv->control, hdrs, body, 0, 8192)) return false;
    bool ok = h.status == 200;
    char buf[512];
    int r;
    b->returned = 0;
    b->soap_state = 0;
    b->in_result = b->cdata = false;
    while (ok && (r = http_read(&h, buf, sizeof buf)) > 0)
        for (int i = 0; i < r; i++) soap_char(b, buf[i]);
    http_close(&h);
    return ok;
}

int dlna_browse(const dlna_server_t *srv, const char *object_id, int level, dlna_progress_fn progress)
{
    char path[64];
    vfs_mkdir(LIB_DIR);
    vfs_mkdir(DLNA_DIR);
    level_path(path, sizeof path, level);
    bp_t *b = calloc(1, sizeof *b);
    if (!b) return -1;
    if (!(b->out = vfs_open(path, VFS_WRITE))) { free(b); return -1; }
    int result = 0;
    uint32_t start = 0;
    for (;;) {
        if (!browse_page(srv, object_id, start, b)) { result = start ? 0 : -1; break; }
        start += b->returned;
        if (progress) progress(start, b->total);
        if (!b->returned || start >= b->total || b->full) break;
    }
    vfs_close(b->out);
    if (result == 0) result = (int)b->written;
    free(b);
    return result;
}

static bool read_rec(const char *path, uint32_t i, track_t *t)
{
    vfs_file *f = vfs_open(path, VFS_READ);
    if (!f) return false;
    bool ok = vfs_seek(f, i * (uint32_t)sizeof *t) && vfs_read(f, t, sizeof *t) == sizeof *t;
    vfs_close(f);
    return ok;
}

bool dlna_record(int level, uint32_t i, track_t *t)
{
    char p[64];
    level_path(p, sizeof p, level);
    return read_rec(p, i, t);
}

bool dlna_queue_track(int q, uint32_t i, track_t *t)
{
    char p[64];
    queue_path(p, sizeof p, q);
    return read_rec(p, i, t);
}

int dlna_make_queue(int level, uint32_t sel, int q, uint32_t *pos)
{
    char lp[64], qp[64];
    level_path(lp, sizeof lp, level);
    queue_path(qp, sizeof qp, q);
    vfs_file *in = vfs_open(lp, VFS_READ), *out = in ? vfs_open(qp, VFS_WRITE) : NULL;
    int n = 0;
    *pos = 0;
    track_t *t = malloc(sizeof *t);
    if (in && out && t) {
        for (uint32_t i = 0; vfs_read(in, t, sizeof *t) == sizeof *t; i++) {
            if (t->codec == CODEC_NONE) continue;
            if (i == sel) *pos = (uint32_t)n;
            if (vfs_write(out, t, sizeof *t) != sizeof *t) break;
            n++;
        }
    }
    free(t);
    if (out) vfs_close(out);
    if (in) vfs_close(in);
    return n;
}
