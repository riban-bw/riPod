#include "codec.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ivorbisfile.h"
#include "vfs.h"

struct codec {
    codec_id_t id;
    vfs_file  *f;
    uint32_t   rate;
    int        channels;
    uint32_t   length_ms;
    /* Vorbis */
    OggVorbis_File *vf;
    /* WAV */
    uint32_t   data_off, data_len, data_pos;
    int        bits;
    /* scratch for channel conversion */
    int16_t    tmp[1024];
};

codec_id_t codec_from_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return CODEC_NONE;
    if (!strcasecmp(dot, ".ogg") || !strcasecmp(dot, ".oga")) return CODEC_VORBIS;
    if (!strcasecmp(dot, ".wav")) return CODEC_WAV;
    return CODEC_NONE;
}

/* ---- Tremor I/O callbacks over vfs ---- */
static size_t cb_read(void *ptr, size_t size, size_t n, void *ds)
{
    int r = vfs_read((vfs_file *)ds, ptr, (int)(size * n));
    return r > 0 ? (size_t)r / size : 0;
}
static int cb_seek(void *ds, ogg_int64_t off, int whence)
{
    vfs_file *f = ds;
    int64_t pos = off;
    if (whence == 1) pos += vfs_tell(f);
    else if (whence == 2) pos += vfs_size(f);
    if (pos < 0 || pos > (int64_t)vfs_size(f)) return -1;
    return vfs_seek(f, (uint32_t)pos) ? 0 : -1;
}
static int  cb_close(void *ds) { (void)ds; return 0; }   /* we close ourselves */
static long cb_tell(void *ds)  { return (long)vfs_tell((vfs_file *)ds); }

static const ov_callbacks vorbis_cbs = { cb_read, cb_seek, cb_close, cb_tell };

/* ---- WAV header ---- */
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

static bool wav_open(codec_t *c)
{
    uint8_t h[12], ck[8], fmt[16];
    if (vfs_read(c->f, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return false;
    bool have_fmt = false;
    while (vfs_read(c->f, ck, 8) == 8) {
        uint32_t len = le32(ck + 4), at = vfs_tell(c->f);
        if (!memcmp(ck, "fmt ", 4) && len >= 16) {
            if (vfs_read(c->f, fmt, 16) != 16) return false;
            if (le16(fmt) != 1) return false;                 /* PCM only */
            c->channels = le16(fmt + 2);
            c->rate     = le32(fmt + 4);
            c->bits     = le16(fmt + 14);
            if (c->bits != 16 || c->channels < 1 || c->channels > 2) return false;
            have_fmt = true;
        } else if (!memcmp(ck, "data", 4) && have_fmt) {
            c->data_off = at;
            c->data_len = len;
            if (c->data_off + c->data_len > vfs_size(c->f))
                c->data_len = vfs_size(c->f) - c->data_off;
            c->data_len -= c->data_len % (c->channels * 2);
            c->length_ms = (uint32_t)((uint64_t)c->data_len * 1000 / (c->rate * c->channels * 2));
            return true;
        }
        if (!vfs_seek(c->f, at + len + (len & 1))) return false;
    }
    return false;
}

codec_t *codec_open(const char *path, codec_id_t id)
{
    codec_t *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->id = id;
    if (!(c->f = vfs_open(path, VFS_READ))) goto fail;

    if (id == CODEC_VORBIS) {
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
    if (id == CODEC_WAV && wav_open(c)) return c;

fail:
    if (c->f) vfs_close(c->f);
    free(c);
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
    uint32_t left = (c->data_len - c->data_pos) / fsz;
    if ((uint32_t)frames > left) frames = left;
    if (c->channels == 2) {
        int r = vfs_read(c->f, out, frames * 4);
        done = r > 0 ? r / 4 : 0;
    } else {
        int r = vfs_read(c->f, out, frames * 2);
        done = r > 0 ? r / 2 : 0;
        to_stereo(out, out, done, 1);
    }
    c->data_pos += done * fsz;
    return done;
}

bool codec_seek_ms(codec_t *c, uint32_t ms)
{
    if (ms > c->length_ms) ms = c->length_ms;
    if (c->id == CODEC_VORBIS) return ov_time_seek(c->vf, ms) == 0;
    uint32_t fsz = 2 * c->channels;
    uint32_t pos = (uint32_t)((uint64_t)ms * c->rate / 1000) * fsz;
    if (pos > c->data_len) pos = c->data_len;
    c->data_pos = pos;
    return vfs_seek(c->f, c->data_off + pos);
}

void codec_close(codec_t *c)
{
    if (!c) return;
    if (c->vf) { ov_clear(c->vf); free(c->vf); }
    vfs_close(c->f);
    free(c);
}
