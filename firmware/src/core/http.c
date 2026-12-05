#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool url_split(const char *url, char *host, int hn, uint16_t *port, const char **path)
{
    if (strncasecmp(url, "http://", 7)) return false;
    const char *h = url + 7, *e = h;
    while (*e && *e != '/' && *e != ':') e++;
    if (e == h || e - h >= hn) return false;
    memcpy(host, h, (size_t)(e - h));
    host[e - h] = 0;
    *port = 80;
    if (*e == ':') {
        *port = (uint16_t)strtoul(e + 1, (char **)&e, 10);
        if (!*port) return false;
    }
    *path = *e ? e : "/";
    return true;
}

void url_join(const char *base, const char *ref, char *out, int n)
{
    if (!strncasecmp(ref, "http://", 7)) { snprintf(out, (size_t)n, "%s", ref); return; }
    char host[64];
    uint16_t port;
    const char *path;
    if (!url_split(base, host, sizeof host, &port, &path)) { snprintf(out, (size_t)n, "%s", ref); return; }
    if (ref[0] == '/') {
        snprintf(out, (size_t)n, "http://%s:%u%s", host, port, ref);
    } else {
        const char *slash = strrchr(path, '/');
        int dir = slash ? (int)(slash - path) + 1 : 1;
        snprintf(out, (size_t)n, "http://%s:%u%.*s%s", host, port, dir, path, ref);
    }
}

/* ---- buffered reads ---- */

static int fill(http_t *h)
{
    h->bpos = 0;
    h->blen = net_read(h->c, h->buf, sizeof h->buf, HTTP_TIMEOUT_MS);
    if (h->blen < 0) { h->blen = 0; return -1; }
    return h->blen;
}

static int getc_(http_t *h)
{
    if (h->bpos >= h->blen && fill(h) <= 0) return -1;
    return h->buf[h->bpos++];
}

/* One header line, without its CRLF. False at EOF or if too long. */
static bool line(http_t *h, char *out, int n)
{
    int k = 0, ch;
    while ((ch = getc_(h)) >= 0) {
        if (ch == '\n') { out[k > 0 && out[k - 1] == '\r' ? k - 1 : k] = 0; return true; }
        if (k < n - 1) out[k++] = (char)ch;
    }
    return false;
}

/* Raw body bytes (after chunk framing is removed by http_read). */
static int raw(http_t *h, uint8_t *dst, int n)
{
    if (h->bpos < h->blen) {
        int k = h->blen - h->bpos < n ? h->blen - h->bpos : n;
        memcpy(dst, h->buf + h->bpos, (size_t)k);
        h->bpos += k;
        return k;
    }
    return net_read(h->c, dst, n, HTTP_TIMEOUT_MS);
}

/* ---- request ---- */

static bool request(http_t *h, const char *method, const char *url, const char *headers,
                    const char *body, uint32_t offset, int rx_buffer, char *location, int ln)
{
    char host[64], req[640];
    uint16_t port;
    const char *path;
    memset(h, 0, sizeof *h);
    if (!url_split(url, host, sizeof host, &port, &path)) return false;
    if (!(h->c = net_connect(host, port, rx_buffer))) return false;

    int blen = body ? (int)strlen(body) : 0;
    int n = snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: %s:%u\r\n"
                     "User-Agent: riPod/1.0 UPnP/1.0 DLNADOC/1.50\r\nConnection: close\r\n",
                     method, path, host, port);
    if (offset && n < (int)sizeof req)
        n += snprintf(req + n, sizeof req - (size_t)n, "Range: bytes=%lu-\r\n", (unsigned long)offset);
    if (body && n < (int)sizeof req)
        n += snprintf(req + n, sizeof req - (size_t)n, "Content-Length: %d\r\n", blen);
    if (n >= (int)sizeof req - 2) return false;
    if (!net_write(h->c, req, n) || (headers && !net_write(h->c, headers, (int)strlen(headers))) ||
        !net_write(h->c, "\r\n", 2) || (blen && !net_write(h->c, body, blen)))
        return false;

    char l[384];
    if (!line(h, l, sizeof l) || sscanf(l, "HTTP/%*d.%*d %d", &h->status) != 1) return false;
    long clen = -1;
    unsigned long r0 = 0, r1 = 0, rt = 0;
    bool ranged = false;
    location[0] = 0;
    for (;;) {
        if (!line(h, l, sizeof l)) return false;
        if (!l[0]) break;
        if (!strncasecmp(l, "Content-Length:", 15)) clen = strtol(l + 15, NULL, 10);
        else if (!strncasecmp(l, "Transfer-Encoding:", 18) && strstr(l + 18, "chunked")) h->chunked = true;
        else if (!strncasecmp(l, "Content-Range:", 14) &&
                 sscanf(l + 14, " bytes %lu-%lu/%lu", &r0, &r1, &rt) >= 2) ranged = true;
        else if (!strncasecmp(l, "Location:", 9)) {
            const char *v = l + 9;
            while (*v == ' ') v++;
            if ((int)strlen(v) < ln) strcpy(location, v);
        }
    }
    h->left = h->chunked ? UINT32_MAX : clen >= 0 ? (uint32_t)clen : UINT32_MAX;
    if (h->status == 206 && ranged) {
        h->start = (uint32_t)r0;
        h->total = (uint32_t)rt;
    } else {
        h->start = 0;
        h->total = clen >= 0 && !h->chunked ? (uint32_t)clen : 0;
    }
    if (!strcmp(method, "HEAD")) h->left = 0;
    return true;
}

bool http_open(http_t *h, const char *method, const char *url, const char *headers,
               const char *body, uint32_t offset, int rx_buffer)
{
    char cur[256], loc[256];
    snprintf(cur, sizeof cur, "%s", url);
    for (int hops = 0; hops < 4; hops++) {
        if (!request(h, method, cur, headers, body, offset, rx_buffer, loc, sizeof loc)) {
            http_close(h);
            return false;
        }
        bool redirect = (h->status == 301 || h->status == 302 || h->status == 303 ||
                         h->status == 307 || h->status == 308) && loc[0];
        if (!redirect) return true;
        http_close(h);
        char next[256];
        url_join(cur, loc, next, sizeof next);
        snprintf(cur, sizeof cur, "%s", next);
        if (h->status == 303) { method = "GET"; body = NULL; }
    }
    return false;
}

int http_read(http_t *h, void *dst, int n)
{
    if (!h->c || h->eof) return 0;
    if (h->chunked && !h->chunk_left) {
        /* Each chunk's data ends with a CRLF, read here as an empty line
         * before the next size line (the first chunk has none). */
        char l[32];
        if (!line(h, l, sizeof l)) return -1;
        if (!l[0] && !line(h, l, sizeof l)) return -1;
        h->chunk_left = (uint32_t)strtoul(l, NULL, 16);
        if (!h->chunk_left) { h->eof = true; return 0; }
    }
    uint32_t cap = h->chunked ? h->chunk_left : h->left;
    if (cap == 0) { h->eof = true; return 0; }
    if ((uint32_t)n > cap) n = (int)cap;
    int r = raw(h, dst, n);
    if (r == 0 && h->left == UINT32_MAX && !h->chunked) { h->eof = true; return 0; }
    if (r <= 0) return -1;
    if (h->chunked) h->chunk_left -= (uint32_t)r;
    else if (h->left != UINT32_MAX) h->left -= (uint32_t)r;
    return r;
}

void http_close(http_t *h)
{
    if (h->c) net_close(h->c);
    h->c = NULL;
}
