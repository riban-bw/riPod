/* Audio decoders behind one interface. Output is always 16-bit stereo.
 * Paths are card files or http:// URLs (stream.h). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "stream.h"

typedef enum { CODEC_NONE = 0, CODEC_VORBIS = 1, CODEC_WAV = 2,
               CODEC_MP3 = 3, CODEC_FLAC = 4 } codec_id_t;

typedef struct codec codec_t;

codec_id_t codec_from_path(const char *path);
codec_id_t codec_from_mime(const char *mime);    /* DLNA protocolInfo type */
codec_t   *codec_open(const char *path, codec_id_t id);
uint32_t   codec_rate(const codec_t *c);
uint32_t   codec_length_ms(const codec_t *c);
int        codec_read(codec_t *c, int16_t *stereo, int frames);  /* 0 = EOF */
bool       codec_seek_ms(codec_t *c, uint32_t ms);
void       codec_close(codec_t *c);

/* MP3 stream layout, shared with the tag reader (tags.c). */
typedef struct {
    uint32_t data_start, data_end;   /* first frame .. end of audio       */
    uint32_t rate, length_ms, bitrate_kbps;
    int      channels;
    bool     have_toc;               /* Xing seek table (VBR)             */
    uint8_t  toc[100];
} mp3_info_t;
bool mp3_probe(stream_t *s, mp3_info_t *mi);
