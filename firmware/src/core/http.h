/* Minimal blocking HTTP/1.1 client over hal.h's net_* (http.c): one request
 * per connection, Content-Length or chunked bodies, byte ranges, and up to
 * three redirects. Used for DLNA (dlna.c) and streaming (stream.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hal.h"

#define HTTP_TIMEOUT_MS 8000

typedef struct {
    net_conn *c;
    int       status;
    uint32_t  start;        /* offset of the body in the resource          */
    uint32_t  total;        /* size of the whole resource, 0 if unknown    */
    uint32_t  left;         /* body bytes still to come, UINT32_MAX if not
                               known (read until the server closes)        */
    bool      chunked;
    uint32_t  chunk_left;
    bool      eof;
    uint8_t   buf[512];
    int       blen, bpos;
} http_t;

/* Sends the request and reads the reply's headers. headers: extra header
 * lines, each ending "\r\n" (or NULL). offset > 0 asks for bytes from there
 * on. False if the server can't be reached or the reply is malformed. */
bool http_open(http_t *h, const char *method, const char *url, const char *headers,
               const char *body, uint32_t offset, int rx_buffer);
int  http_read(http_t *h, void *dst, int n);    /* 0 at the end, -1 on error */
void http_close(http_t *h);

/* "http://host[:port]/path" -> host, port and a pointer to "/path". */
bool url_split(const char *url, char *host, int hn, uint16_t *port, const char **path);
/* Resolves ref (absolute, "/abs" or "rel") against base into out. */
void url_join(const char *base, const char *ref, char *out, int n);
