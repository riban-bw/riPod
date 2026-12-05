#include "player.h"
#include <string.h>
#include "codec.h"
#include "dlna.h"
#include "config.h"
#include "hal.h"

/* ------------------------------------------------------------------ */
/* Command queue: single producer (UI) / single consumer (player)      */
/* ------------------------------------------------------------------ */
enum { C_PLAY, C_RESUME, C_TOGGLE, C_NEXT, C_PREV, C_SEEK_REL, C_SEEK_TO,
       C_REPEAT, C_SHUFFLE, C_SHUTDOWN };

typedef struct {
    uint8_t     op;
    int32_t     a;
    uint32_t    b, c, d, e;
    tracklist_t l;
} cmd_t;

#define CQ 16
static cmd_t             cq[CQ];
static volatile uint32_t cq_head, cq_tail;      /* head: UI, tail: player */
static volatile uint32_t cmd_posted, cmd_done;
static volatile int      volume = 20;

static void post(cmd_t c)
{
    while ((cq_head + 1) % CQ == cq_tail) hal_player_yield();   /* full */
    cq[cq_head] = c;
    hal_dmb();
    cq_head = (cq_head + 1) % CQ;
    cmd_posted++;
}

/* ------------------------------------------------------------------ */
/* Status snapshot (seqlock written by the player)                     */
/* ------------------------------------------------------------------ */
static player_info_t     info;
static volatile uint32_t info_seq;

static void info_begin(void) { info_seq++; hal_dmb(); }
static void info_end(void)   { hal_dmb(); info_seq++; }

void player_get_info(player_info_t *out)
{
    for (;;) {
        uint32_t s = info_seq;
        if (s & 1) continue;
        hal_dmb();
        memcpy(out, &info, sizeof *out);
        hal_dmb();
        if (info_seq == s) return;
    }
}

/* ------------------------------------------------------------------ */
/* Player state (audio context only)                                   */
/* ------------------------------------------------------------------ */
static lib_handle_t lh;
static bool         lh_open;
static codec_t     *cur;
static uint32_t     cur_rate, pending_rate;
static uint32_t     base_ms;          /* track position of frames_out == 0 */
static uint64_t     frames_out;       /* frames handed to audio since base */
static repeat_t     repeat;
static int16_t      gain_q15[VOLUME_STEPS + 1];

/* Shuffle: keyed Feistel permutation of [0, n) with cycle walking, so a
 * queue of any length needs no RAM. Position 0 is always the start song. */
static uint32_t mix(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}

static uint32_t feistel(uint32_t i, uint32_t n, uint32_t seed)
{
    int bits = 2;
    while ((1u << bits) < n) bits += 2;
    int h = bits / 2;
    uint32_t mask = (1u << h) - 1;
    do {
        uint32_t L = i >> h, R = i & mask;
        for (uint32_t r = 0; r < 4; r++) {
            uint32_t nl = R;
            R = L ^ (mix(R ^ seed ^ (r * 0x9e3779b9u)) & mask);
            L = nl;
        }
        i = (L << h) | R;
    } while (i >= n);
    return i;
}

static uint32_t order(uint32_t k)
{
    uint32_t n = info.qlen;
    if (!info.shuffle || n <= 1) return k;
    if (k == 0) return info.slot;
    uint32_t p = feistel(k, n, info.seed);
    return p == info.slot ? feistel(0, n, info.seed) : p;
}

static volatile bool unity_gain;

static void apply_volume(int16_t *b, int frames)
{
    if (unity_gain) return;
    int g = gain_q15[volume];
    if (g >= 32767) return;
    for (int i = 0; i < frames * 2; i++) b[i] = (int16_t)((b[i] * g) >> 15);
}

static void close_track(void)
{
    if (cur) codec_close(cur);
    cur = NULL;
}

static void set_state(pstate_t s)
{
    info_begin();
    info.state = s;
    info_end();
    audio_pause(s != PS_PLAYING);
    hal_audio_amp(s == PS_PLAYING);
}

/* Opens queue position qpos. Tries following tracks if files are bad. */
static bool open_track(uint32_t qpos, uint32_t start_ms)
{
    static track_t t;
    close_track();
    bool dlna = info.list.idx == IDX_DLNA;      /* list.start: queue file */
    if (!dlna && !lh_open) lh_open = lib_open(&lh);
    for (uint32_t tries = 0; (dlna || lh_open) && tries < info.qlen && tries < 32; tries++) {
        uint32_t q = (qpos + tries) % info.qlen;
        if (dlna) {
            if (!dlna_queue_track((int)info.list.start, order(q), &t)) continue;
        } else {
            int id = lib_index_id(&lh, info.list.idx, info.list.start + order(q));
            if (id < 0 || !lib_get_track(&lh, (uint16_t)id, &t)) continue;
        }
        cur = codec_open(t.path, (codec_id_t)t.codec);
        if (!cur) continue;
        if (start_ms) codec_seek_ms(cur, start_ms);
        if (codec_rate(cur) != cur_rate) pending_rate = codec_rate(cur);
        base_ms = start_ms;
        frames_out = 0;
        info_begin();
        info.qpos = q;
        info.pos_ms = start_ms;
        info.len_ms = codec_length_ms(cur) ? codec_length_ms(cur) : t.duration_ms;
        info.track_seq++;
        strcpy(info.title, t.title);
        strcpy(info.artist, t.artist);
        strcpy(info.album, t.album);
        info_end();
        return true;
    }
    return false;
}

static void stop_all(void)
{
    close_track();
    audio_flush();
    set_state(PS_STOPPED);
}

/* End of track or user skip. manual=true ignores REPEAT_ONE. */
static void advance(int dir, bool manual)
{
    uint32_t q = info.qpos;
    if (!manual && repeat == REPEAT_ONE) {
        /* same position */
    } else if (dir > 0) {
        if (q + 1 < info.qlen) q++;
        else if (repeat == REPEAT_ALL || manual) q = 0;
        else { close_track(); set_state(PS_STOPPED); return; }
    } else {
        q = q ? q - 1 : (repeat == REPEAT_ALL ? info.qlen - 1 : 0);
    }
    if (manual) audio_flush();
    if (!open_track(q, 0)) stop_all();
}

static uint32_t current_pos_ms(void)
{
    if (!cur || !cur_rate) return base_ms;
    int64_t played = (int64_t)frames_out - audio_queued_frames();
    if (played < 0) played = 0;
    return base_ms + (uint32_t)(played * 1000 / cur_rate);
}

static void do_seek(uint32_t ms)
{
    if (!cur) return;
    if (info.len_ms && ms >= info.len_ms) ms = info.len_ms - 1;
    audio_flush();
    codec_seek_ms(cur, ms);
    base_ms = ms;
    frames_out = 0;
    info_begin();
    info.pos_ms = ms;
    info_end();
}

static void handle(const cmd_t *c)
{
    switch (c->op) {
    case C_PLAY:            /* a=shuffle b=list index */
    case C_RESUME:          /* a=shuffle b=qpos c=seed d=slot e=ms */
        stop_all();
        info_begin();
        info.list = c->l;
        info.qlen = c->l.count;
        info.have_queue = c->l.count > 0;
        info.shuffle = c->a != 0;
        info.seed = c->op == C_RESUME ? c->c : mix(hal_millis() ^ c->b ^ 0x5bd1e995u);
        info.slot = c->op == C_RESUME ? c->d : c->b;
        info_end();
        if (!info.have_queue) break;
        if (c->op == C_PLAY) {
            if (open_track(info.shuffle ? 0 : c->b, 0)) set_state(PS_PLAYING);
        } else if (open_track(c->b, c->e)) {
            set_state(PS_PAUSED);
        }
        break;
    case C_TOGGLE:
        if (info.state == PS_PLAYING) set_state(PS_PAUSED);
        else if (cur) set_state(PS_PLAYING);
        else if (info.have_queue && open_track(info.qpos, 0)) set_state(PS_PLAYING);
        break;
    case C_NEXT:
        if (info.have_queue) advance(+1, true);
        break;
    case C_PREV:
        if (!info.have_queue) break;
        if (current_pos_ms() > 3000) do_seek(0);
        else advance(-1, true);
        break;
    case C_SEEK_REL: {
        int64_t t = (int64_t)current_pos_ms() + c->a;
        do_seek(t < 0 ? 0 : (uint32_t)t);
        break;
    }
    case C_SEEK_TO:
        do_seek(c->b);
        break;
    case C_REPEAT:
        repeat = (repeat_t)c->a;
        break;
    case C_SHUFFLE:
        if (!info.have_queue || info.shuffle == (c->a != 0)) break;
        {
            uint32_t slot = order(info.qpos);    /* keep the current song */
            info_begin();
            info.shuffle = c->a != 0;
            info.seed = mix(hal_millis() + 0x2545F491u);
            info_end();
            info_begin();
            info.slot = slot;
            info.qpos = info.shuffle ? 0 : slot;
            info_end();
        }
        break;
    case C_SHUTDOWN:
        stop_all();
        if (lh_open) lib_close(&lh);
        lh_open = false;
        break;
    }
}

void player_task(void)
{
    while (cq_tail != cq_head) {
        hal_dmb();
        cmd_t c = cq[cq_tail];
        cq_tail = (cq_tail + 1) % CQ;
        handle(&c);
        cmd_done++;
    }
    if (info.state != PS_PLAYING || !cur) return;

    for (int i = 0; i < 2; i++) {
        if (pending_rate) {
            if (audio_queued_frames() > 0) break;        /* drain first */
            audio_set_rate(pending_rate);
            cur_rate = pending_rate;
            pending_rate = 0;
        }
        int16_t *b = audio_buffer_get();
        if (!b) break;
        int n = codec_read(cur, b, audio_buffer_frames());
        if (n <= 0) {
            advance(+1, false);
            if (!cur) return;
            continue;
        }
        apply_volume(b, n);
        audio_buffer_put(b, n);
        frames_out += (uint64_t)n;
    }
    info_begin();
    info.pos_ms = current_pos_ms();
    info_end();
}

void player_init(void)
{
    int32_t g = 32767;
    for (int i = VOLUME_STEPS; i > 0; i--) {     /* 1.5 dB per step */
        gain_q15[i] = (int16_t)g;
        g = (g * 27571) >> 15;
    }
    gain_q15[0] = 0;
    memset(&info, 0, sizeof info);
}

/* ---- UI-side API ---- */
void player_play(const tracklist_t *l, uint32_t start, bool shuffle)
{
    post((cmd_t){ .op = C_PLAY, .a = shuffle, .b = start, .l = *l });
}
void player_resume(const tracklist_t *l, uint32_t qpos, uint32_t ms,
                   bool shuffle, uint32_t seed, uint32_t slot)
{
    post((cmd_t){ .op = C_RESUME, .a = shuffle, .b = qpos, .c = seed, .d = slot,
                  .e = ms, .l = *l });
}
void player_toggle(void)            { post((cmd_t){ .op = C_TOGGLE }); }
void player_next(void)              { post((cmd_t){ .op = C_NEXT }); }
void player_prev(void)              { post((cmd_t){ .op = C_PREV }); }
void player_seek_rel(int32_t ms)    { post((cmd_t){ .op = C_SEEK_REL, .a = ms }); }
void player_seek_to(uint32_t ms)    { post((cmd_t){ .op = C_SEEK_TO, .b = ms }); }
void player_set_repeat(repeat_t r)  { post((cmd_t){ .op = C_REPEAT, .a = r }); }
void player_set_shuffle(bool on)    { post((cmd_t){ .op = C_SHUFFLE, .a = on }); }
void player_set_volume(int v)
{
    volume = v < 0 ? 0 : v > VOLUME_STEPS ? VOLUME_STEPS : v;
}
int player_get_volume(void) { return volume; }
void player_set_unity_gain(bool on) { unity_gain = on; }

void player_shutdown(void)
{
    post((cmd_t){ .op = C_SHUTDOWN });
    uint32_t target = cmd_posted;
    while ((int32_t)(cmd_done - target) < 0) hal_player_yield();
}
