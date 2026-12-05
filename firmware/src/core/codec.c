/* Ogg Vorbis (Tremor), MP3 (minimp3), FLAC (dr_flac) and PCM WAV decoders.
 * The libraries are compiled in codec_impl.c. */
#include "codec.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "dr_flac.h"
#include "ivorbisfile.h"
#include "minimp3.h"

#define MP3_BUF (16 * 1024)

struct codec {
    codec_id_t id;
    stream_t  *f;
    uint32_t   rate;
    int        channels;
    uint32_t   length_ms;
    /* Vorbis */
    OggVorbis_File *vf;
    /* WAV */
    uint32_t   data_off, data_len, data_pos;
    int        bits;
    /* MP3 */
    mp3dec_t  *mp3;
    mp3_info_t mi;
    uint8_t   *mbuf;
    int        mlen, mpos;
    bool       meof;
    int16_t   *mpcm;
    int        mpcm_n, mpcm_pos, mpcm_ch;
    /* FLAC */
    drflac    *flac;
    /* scratch for channel conversion */
    int16_t    tmp[1024];
};

codec_id_t codec_from_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return CODEC_NONE;
    if (!strcasecmp(dot, ".ogg") || !strcasecmp(dot, ".oga")) return CODEC_VORBIS;
    if (!strcasecmp(dot, ".wav")) return CODEC_WAV;
    if (!strcasecmp(dot, ".mp3")) return CODEC_MP3;
    if (!strcasecmp(dot, ".flac")) return CODEC_FLAC;
    return CODEC_NONE;
}

codec_id_t codec_from_mime(const char *m)
{
    if (!strncasecmp(m, "audio/mpeg", 10) || !strncasecmp(m, "audio/mp3", 9)) return CODEC_MP3;
    if (!strncasecmp(m, "audio/flac", 10) || !strncasecmp(m, "audio/x-flac", 12)) return CODEC_FLAC;
    if (!strncasecmp(m, "audio/ogg", 9) || !strncasecmp(m, "audio/x-ogg", 11) ||
        !strncasecmp(m, "application/ogg", 15) || !strncasecmp(m, "audio/vorbis", 12))
        return CODEC_VORBIS;
    if (!strncasecmp(m, "audio/wav", 9) || !strncasecmp(m, "audio/x-wav", 11) ||
        !strncasecmp(m, "audio/wave", 10))
        return CODEC_WAV;
    return CODEC_NONE;
}

/* ---- Tremor I/O callbacks ---- */
static size_t cb_read(void *ptr, size_t size, size_t n, void *ds)
{
    int r = stream_read((stream_t *)ds, ptr, (int)(size * n));
    return r > 0 ? (size_t)r / size : 0;
}
static int cb_seek(void *ds, ogg_int64_t off, int whence)
{
    stream_t *f = ds;
    int64_t pos = off;
    if (whence == 1) pos += stream_tell(f);
    else if (whence == 2) { if (!stream_size(f)) return -1; pos += stream_size(f); }
    if (pos < 0 || (stream_size(f) && pos > (int64_t)stream_size(f))) return -1;
    return stream_seek(f, (uint32_t)pos) ? 0 : -1;
}
static int  cb_close(void *ds) { (void)ds; return 0; }   /* we close ourselves */
static long cb_tell(void *ds)  { return (long)stream_tell((stream_t *)ds); }

static const ov_callbacks vorbis_cbs = { cb_read, cb_seek, cb_close, cb_tell };

/* ---- dr_flac I/O callbacks ---- */
static size_t fl_read(void *u, void *buf, size_t n)
{
    int r = stream_read((stream_t *)u, buf, (int)n);
    return r > 0 ? (size_t)r : 0;
}
static drflac_bool32 fl_seek(void *u, int off, drflac_seek_origin o)
{
    stream_t *f = u;
    int64_t pos = off;
    if (o == DRFLAC_SEEK_CUR) pos += stream_tell(f);
    else if (o == DRFLAC_SEEK_END) { if (!stream_size(f)) return DRFLAC_FALSE; pos += stream_size(f); }
    if (pos < 0) return DRFLAC_FALSE;
    return stream_seek(f, (uint32_t)pos) ? DRFLAC_TRUE : DRFLAC_FALSE;
}
static drflac_bool32 fl_tell(void *u, drflac_int64 *cur)
{
    *cur = stream_tell((stream_t *)u);
    return DRFLAC_TRUE;
}

/* ---- WAV header ---- */
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static bool wav_open(codec_t *c)
{
    uint8_t h[12], ck[8], fmt[16];
    if (stream_read(c->f, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return false;
    bool have_fmt = false;
    while (stream_read(c->f, ck, 8) == 8) {
        uint32_t len = le32(ck + 4), at = stream_tell(c->f);
        if (!memcmp(ck, "fmt ", 4) && len >= 16) {
            if (stream_read(c->f, fmt, 16) != 16) return false;
            if (le16(fmt) != 1) return false;                 /* PCM only */
            c->channels = le16(fmt + 2);
            c->rate     = le32(fmt + 4);
            c->bits     = le16(fmt + 14);
            if (c->bits != 16 || c->channels < 1 || c->channels > 2) return false;
            have_fmt = true;
        } else if (!memcmp(ck, "data", 4) && have_fmt) {
            c->data_off = at;
            c->data_len = len;
            uint32_t size = stream_size(c->f);
            if (size && c->data_off + c->data_len > size) c->data_len = size - c->data_off;
            c->data_len -= c->data_len % (uint32_t)(c->channels * 2);
            c->length_ms = (uint32_t)((uint64_t)c->data_len * 1000 / (c->rate * c->channels * 2));
            return true;
        }
        if (!stream_seek(c->f, at + len + (len & 1))) return false;
    }
    return false;
}

/* ---- MP3 ---- */

static const uint16_t mp3_kbps[2][15] = {
    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 },  /* MPEG-1  */
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },      /* MPEG-2/2.5 */
};
static const uint16_t mp3_hz[3][3] = {
    { 44100, 48000, 32000 }, { 22050, 24000, 16000 }, { 11025, 12000, 8000 },
};

typedef struct { int v; uint32_t hz, kbps, len; int ch; } mp3_hdr_t;   /* v: 0 = MPEG-1 */

/* A layer III frame header at p, or false. */
static bool mp3_hdr(const uint8_t *p, mp3_hdr_t *h)
{
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || ((p[1] >> 1) & 3) != 1) return false;
    int ver = (p[1] >> 3) & 3, bri = p[2] >> 4, sri = (p[2] >> 2) & 3;
    if (ver == 1 || bri == 0 || bri == 15 || sri == 3) return false;
    h->v = ver == 3 ? 0 : ver == 2 ? 1 : 2;
    h->hz = mp3_hz[h->v][sri];
    h->kbps = mp3_kbps[h->v ? 1 : 0][bri];
    h->ch = (p[3] >> 6) == 3 ? 1 : 2;
    h->len = (h->v ? 72000u : 144000u) * h->kbps / h->hz + ((p[2] >> 1) & 1);
    return true;
}

bool mp3_probe(stream_t *s, mp3_info_t *mi)
{
    uint8_t b[4096];
    memset(mi, 0, sizeof *mi);
    uint32_t size = stream_size(s), start = 0;
    if (!stream_seek(s, 0) || stream_read(s, b, 10) != 10) return false;
    if (!memcmp(b, "ID3", 3))                       /* skip the ID3v2 tag */
        start = 10 + ((b[6] & 0x7F) << 21 | (b[7] & 0x7F) << 14 | (b[8] & 0x7F) << 7 | (b[9] & 0x7F)) +
                ((b[5] & 0x10) ? 10 : 0);
    /* Find two consecutive frames within the first 64 KB after the tag. */
    for (uint32_t base = start; base < start + 65536; base += sizeof b - 8) {
        if (!stream_seek(s, base)) return false;
        int n = stream_read(s, b, sizeof b);
        if (n < 8) return false;
        for (int i = 0; i + 4 <= n; i++) {
            mp3_hdr_t h, h2;
            if (!mp3_hdr(b + i, &h)) continue;
            uint8_t nx[4];
            uint32_t at = base + (uint32_t)i;
            if (i + (int)h.len + 4 <= n) memcpy(nx, b + i + h.len, 4);
            else if (!stream_seek(s, at + h.len) || stream_read(s, nx, 4) != 4) continue;
            if (!mp3_hdr(nx, &h2) || h2.hz != h.hz) continue;

            mi->data_start = at;
            mi->rate = h.hz;
            mi->channels = h.ch;
            mi->bitrate_kbps = h.kbps;
            /* Xing/Info (VBR) or VBRI header in the first frame, usually
             * still in b. */
            uint8_t f[200];
            int side = h.v == 0 ? (h.ch == 2 ? 32 : 17) : (h.ch == 2 ? 17 : 9);
            uint32_t spf = h.v == 0 ? 1152 : 576, frames = 0;
            bool have_f = i + (int)sizeof f <= n;
            if (have_f) memcpy(f, b + i, sizeof f);
            else have_f = stream_seek(s, at) && stream_read(s, f, sizeof f) == (int)sizeof f;
            if (have_f) {
                const uint8_t *x = f + 4 + side;
                if (!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4)) {
                    uint32_t flags = be32(x + 4);
                    const uint8_t *q = x + 8;
                    if (flags & 1) { frames = be32(q); q += 4; }
                    if (flags & 2) q += 4;
                    if ((flags & 4) && q + 100 <= f + sizeof f) {
                        memcpy(mi->toc, q, 100);
                        mi->have_toc = true;
                    }
                } else if (!memcmp(f + 36, "VBRI", 4)) {
                    frames = be32(f + 36 + 14);
                }
            }
            mi->data_end = size;
            if (size > 128) {                          /* ID3v1 at the end */
                uint8_t t[3];
                if (stream_seek(s, size - 128) && stream_read(s, t, 3) == 3 && !memcmp(t, "TAG", 3))
                    mi->data_end = size - 128;
            }
            if (frames)
                mi->length_ms = (uint32_t)((uint64_t)frames * spf * 1000 / h.hz);
            else if (mi->data_end > at && h.kbps)
                mi->length_ms = (uint32_t)((uint64_t)(mi->data_end - at) * 8 / h.kbps);
            return stream_seek(s, at);
        }
    }
    return false;
}

static bool mp3_open(codec_t *c)
{
    if (!mp3_probe(c->f, &c->mi)) return false;
    c->mp3 = malloc(sizeof *c->mp3);
    c->mbuf = malloc(MP3_BUF);
    c->mpcm = malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t));
    if (!c->mp3 || !c->mbuf || !c->mpcm) return false;
    mp3dec_init(c->mp3);
    c->rate = c->mi.rate;
    c->channels = c->mi.channels;
    c->length_ms = c->mi.length_ms;
    return true;
}

/* Decodes the next frame into mpcm. False at the end. */
static bool mp3_frame(codec_t *c)
{
    for (int guard = 0; guard < 64; guard++) {
        if (c->mlen - c->mpos < MP3_BUF / 4 && !c->meof) {     /* top up */
            memmove(c->mbuf, c->mbuf + c->mpos, (size_t)(c->mlen - c->mpos));
            c->mlen -= c->mpos;
            c->mpos = 0;
            uint32_t pos = stream_tell(c->f), want = (uint32_t)(MP3_BUF - c->mlen);
            if (c->mi.data_end && pos + want > c->mi.data_end)
                want = c->mi.data_end > pos ? c->mi.data_end - pos : 0;
            int r = want ? stream_read(c->f, c->mbuf + c->mlen, (int)want) : 0;
            if (r <= 0) c->meof = true;
            else c->mlen += r;
        }
        if (c->mpos >= c->mlen) return false;
        mp3dec_frame_info_t fi;
        int n = mp3dec_decode_frame(c->mp3, c->mbuf + c->mpos, c->mlen - c->mpos, c->mpcm, &fi);
        if (!fi.frame_bytes) {                 /* no frame in what's left */
            if (c->meof) return false;
            c->mpos = c->mlen;                 /* drop the junk, refill */
            continue;
        }
        c->mpos += fi.frame_bytes;
        if (n > 0) {
            c->mpcm_n = n;
            c->mpcm_pos = 0;
            c->mpcm_ch = fi.channels;
            return true;
        }
    }
    return false;
}

static int mp3_read(codec_t *c, int16_t *out, int frames)
{
    int done = 0;
    while (done < frames) {
        if (c->mpcm_pos >= c->mpcm_n && !mp3_frame(c)) break;
        int k = c->mpcm_n - c->mpcm_pos;
        if (k > frames - done) k = frames - done;
        const int16_t *src = c->mpcm + c->mpcm_pos * c->mpcm_ch;
        int16_t *dst = out + 2 * done;
        if (c->mpcm_ch == 2) memcpy(dst, src, (size_t)k * 4);
        else for (int i = 0; i < k; i++) dst[2 * i] = dst[2 * i + 1] = src[i];
        c->mpcm_pos += k;
        done += k;
    }
    return done;
}

static bool mp3_seek(codec_t *c, uint32_t ms)
{
    uint32_t span = c->mi.data_end > c->mi.data_start ? c->mi.data_end - c->mi.data_start : 0;
    uint64_t off = 0;
    if (c->length_ms && span) {
        if (c->mi.have_toc) {                  /* Xing table: percent -> 1/256ths */
            uint32_t p1000 = (uint32_t)((uint64_t)ms * 100000 / c->length_ms);
            uint32_t p = p1000 / 1000, frac = p1000 % 1000;
            if (p > 99) { p = 99; frac = 1000; }
            uint32_t a = c->mi.toc[p], b = p < 99 ? c->mi.toc[p + 1] : 256;
            off = ((uint64_t)a * 1000 + (b - a) * frac) * span / 256000;
        } else {
            off = (uint64_t)ms * span / c->length_ms;
        }
    }
    /* A frame's data can start up to the bit reservoir's size before it
     * (511 bytes in MPEG-1, 255 in MPEG-2), and the decoder discards frames
     * until it has that much. Starting that much earlier makes up for them. */
    uint32_t reservoir = c->mi.rate >= 32000 ? 511 : 255;
    off = off > reservoir ? off - reservoir : 0;
    if (!stream_seek(c->f, c->mi.data_start + (uint32_t)off)) return false;
    mp3dec_init(c->mp3);
    c->mlen = c->mpos = 0;
    c->meof = false;
    c->mpcm_n = c->mpcm_pos = 0;
    return true;
}

/* ---- FLAC ---- */

static int flac_read(codec_t *c, int16_t *out, int frames)
{
    int ch = c->channels;
    if (ch == 2) return (int)drflac_read_pcm_frames_s16(c->flac, (drflac_uint64)frames, out);
    int done = 0, cap = (int)(sizeof c->tmp / sizeof c->tmp[0]) / ch;
    while (done < frames) {
        int want = frames - done < cap ? frames - done : cap;
        int n = (int)drflac_read_pcm_frames_s16(c->flac, (drflac_uint64)want, c->tmp);
        if (n <= 0) break;
        int16_t *dst = out + 2 * done;
        for (int i = 0; i < n; i++) {
            dst[2 * i]     = c->tmp[i * ch];
            dst[2 * i + 1] = c->tmp[i * ch + (ch > 1)];
        }
        done += n;
    }
    return done;
}

/* ---- common ---- */

codec_t *codec_open(const char *path, codec_id_t id)
{
    codec_t *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->id = id;
    if (!(c->f = stream_open(path))) goto fail;

    switch (id) {
    case CODEC_VORBIS: {
        if (!(c->vf = calloc(1, sizeof *c->vf))) goto fail;
        if (ov_open_callbacks(c->f, c->vf, NULL, 0, vorbis_cbs) < 0) {
            free(c->vf);
            c->vf = NULL;
            goto fail;
        }
        vorbis_info *vi = ov_info(c->vf, -1);
        c->rate = vi->rate;
        c->channels = vi->channels;
        ogg_int64_t t = ov_time_total(c->vf, -1);
        c->length_ms = t > 0 ? (uint32_t)t : 0;
        return c;
    }
    case CODEC_WAV:
        if (wav_open(c)) return c;
        break;
    case CODEC_MP3:
        if (mp3_open(c)) return c;
        break;
    case CODEC_FLAC:
        c->flac = drflac_open(fl_read, fl_seek, fl_tell, c->f, NULL);
        if (!c->flac || !c->flac->channels) break;
        c->rate = c->flac->sampleRate;
        c->channels = c->flac->channels;
        if (c->flac->totalPCMFrameCount && c->rate)
            c->length_ms = (uint32_t)(c->flac->totalPCMFrameCount * 1000 / c->rate);
        return c;
    default:
        break;
    }

fail:
    codec_close(c);
    return NULL;
}

uint32_t codec_rate(const codec_t *c)      { return c->rate; }
uint32_t codec_length_ms(const codec_t *c) { return c->length_ms; }

/* Convert n frames of `ch`-channel interleaved samples in src to stereo. */
static void to_stereo(int16_t *dst, const int16_t *src, int n, int ch)
{
    if (ch == 1) {
        for (int i = n - 1; i >= 0; i--) dst[2 * i] = dst[2 * i + 1] = src[i];
    } else {
        for (int i = 0; i < n; i++) {
            dst[2 * i]     = src[ch * i];
            dst[2 * i + 1] = src[ch * i + 1];
        }
    }
}

int codec_read(codec_t *c, int16_t *out, int frames)
{
    int done = 0;
    if (c->id == CODEC_MP3) return mp3_read(c, out, frames);
    if (c->id == CODEC_FLAC) return flac_read(c, out, frames);
    if (c->id == CODEC_VORBIS) {
        int bs;
        while (done < frames) {
            int want = frames - done;
            int16_t *dst = out + 2 * done;
            long r;
            if (c->channels == 2) {
                r = ov_read(c->vf, dst, want * 4, &bs);
                if (r <= 0) { if (r == OV_HOLE) continue; break; }
                done += r / 4;
            } else {
                int cap = (int)(sizeof c->tmp / sizeof c->tmp[0]) / c->channels;
                if (want > cap) want = cap;
                r = ov_read(c->vf, c->tmp, want * 2 * c->channels, &bs);
                if (r <= 0) { if (r == OV_HOLE) continue; break; }
                int n = r / (2 * c->channels);
                to_stereo(dst, c->tmp, n, c->channels);
                done += n;
            }
        }
        return done;
    }
    /* WAV (little-endian PCM16; RP2350 and hosts are little-endian) */
    int fsz = 2 * c->channels;
    uint32_t left = (c->data_len - c->data_pos) / (uint32_t)fsz;
    if ((uint32_t)frames > left) frames = (int)left;
    if (c->channels == 2) {
        int r = stream_read(c->f, out, frames * 4);
        done = r > 0 ? r / 4 : 0;
    } else {
        int r = stream_read(c->f, out, frames * 2);
        done = r > 0 ? r / 2 : 0;
        to_stereo(out, out, done, 1);
    }
    c->data_pos += (uint32_t)(done * fsz);
    return done;
}

bool codec_seek_ms(codec_t *c, uint32_t ms)
{
    if (c->length_ms && ms > c->length_ms) ms = c->length_ms;
    switch (c->id) {
    case CODEC_VORBIS: return ov_time_seek(c->vf, ms) == 0;
    case CODEC_MP3:    return mp3_seek(c, ms);
    case CODEC_FLAC:   return drflac_seek_to_pcm_frame(c->flac, (drflac_uint64)ms * c->rate / 1000);
    default: break;
    }
    uint32_t fsz = 2 * (uint32_t)c->channels;
    uint32_t pos = (uint32_t)((uint64_t)ms * c->rate / 1000) * fsz;
    if (pos > c->data_len) pos = c->data_len;
    c->data_pos = pos;
    return stream_seek(c->f, c->data_off + pos);
}

void codec_close(codec_t *c)
{
    if (!c) return;
    if (c->vf) { ov_clear(c->vf); free(c->vf); }
    if (c->flac) drflac_close(c->flac);
    free(c->mp3);
    free(c->mbuf);
    free(c->mpcm);
    stream_close(c->f);
    free(c);
}
