/* Audio decoders behind one interface. Output is always 16-bit stereo. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { CODEC_NONE = 0, CODEC_VORBIS = 1, CODEC_WAV = 2 } codec_id_t;

typedef struct codec codec_t;

codec_id_t codec_from_path(const char *path);
codec_t   *codec_open(const char *path, codec_id_t id);
uint32_t   codec_rate(const codec_t *c);
uint32_t   codec_length_ms(const codec_t *c);
int        codec_read(codec_t *c, int16_t *stereo, int frames);  /* 0 = EOF */
bool       codec_seek_ms(codec_t *c, uint32_t ms);
void       codec_close(codec_t *c);
