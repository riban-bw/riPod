/* Byte streams for the decoders: a file on the card (vfs.h) or an http://
 * URL (http.h, for DLNA). HTTP streams seek with a new byte-range request,
 * or by reading ahead for short forward hops. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct stream stream_t;

bool      stream_is_url(const char *path);
stream_t *stream_open(const char *path);
int       stream_read(stream_t *s, void *buf, int len);   /* bytes, 0 at end, -1 error */
bool      stream_seek(stream_t *s, uint32_t pos);
uint32_t  stream_tell(stream_t *s);
uint32_t  stream_size(stream_t *s);                      /* 0 if unknown */
void      stream_close(stream_t *s);
