/* Decoder checks on the test card (make_test_card.sh): every format opens
 * with the right rate and length, decodes to about that length, and seeks
 * to about the right place. Links the simulator's core and HAL.
 * Usage: test_codec <card_dir> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/core/codec.h"
#include "../src/core/library.h"
#include "sim.h"

static int fails;

static void check(const char *path, uint32_t rate, uint32_t len_ms, const char *title)
{
    codec_t *c = codec_open(path, codec_from_path(path));
    if (!c) { printf("FAIL: %s: won't open\n", path); fails++; return; }
    static int16_t buf[2 * 1024];
    uint64_t frames = 0;
    int n;
    while ((n = codec_read(c, buf, 1024)) > 0) frames += (uint64_t)n;
    uint32_t got_ms = (uint32_t)(frames * 1000 / codec_rate(c));
    /* Seek to the middle: what's left should be about half. */
    codec_seek_ms(c, len_ms / 2);
    uint64_t rest = 0;
    while ((n = codec_read(c, buf, 1024)) > 0) rest += (uint64_t)n;
    uint32_t rest_ms = (uint32_t)(rest * 1000 / codec_rate(c));
    track_t t;
    memset(&t, 0, sizeof t);
    bool tags = tags_read(path, &t);
    bool ok = codec_rate(c) == rate &&
              abs((int)codec_length_ms(c) - (int)len_ms) <= (int)len_ms / 20 &&
              abs((int)got_ms - (int)len_ms) <= (int)len_ms / 20 &&
              abs((int)rest_ms - (int)len_ms / 2) <= (int)len_ms / 10 &&
              tags && !strcmp(t.title, title) &&
              abs((int)t.duration_ms - (int)len_ms) <= (int)len_ms / 20;
    printf("%s %-36s %5u Hz  length %4u ms  decoded %4u ms  after seek %4u ms  \"%s\" %u ms\n",
           ok ? "ok  " : "FAIL", strrchr(path, '/') + 1, codec_rate(c), codec_length_ms(c),
           got_ms, rest_ms, t.title, t.duration_ms);
    if (!ok) fails++;
    codec_close(c);
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: test_codec <card_dir>\n"); return 2; }
    sim_root = argv[1];
    check("/Music/Formats/Mixed/01 CBR.mp3", 44100, 3000, "MP3 Song");
    check("/Music/Formats/Mixed/02 VBR.mp3", 22050, 3000, "Café Mono");
    check("/Music/Formats/Mixed/03 Lossless.flac", 48000, 3000, "FLAC Song");
    check("/Music/The Beatles/Abbey Road/01 Come Together.ogg", 44100, 4000, "Come Together");
    check("/Music/Wav Band/Raw/01 Raw Wave.wav", 44100, 2000, "Raw Wave");
    return fails ? 1 : 0;
}
