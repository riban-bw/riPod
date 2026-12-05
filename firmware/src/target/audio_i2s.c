/* I2S output to the PCM5102A DAC: PIO state machine fed by one DMA channel
 * from a ring of buffers. Runs entirely on core 1 (the DMA IRQ is enabled
 * there). When the ring is empty or paused a silence buffer keeps
 * BCLK/LRCK running so the DAC's PLL, which runs from BCLK, stays locked:
 * the PCM5102A powers down and pops if its clocks stop.
 *
 * The DAC has no control bus. It detects the sample rate by itself, and
 * its XSMT pin (PIN_DAC_XSMT) soft-mutes it.
 *
 * Rates below DAC_MIN_FS (8 to 24 kHz files) are sent at 2x to 4x with
 * each frame repeated, so BCLK stays at or above 1 MHz.
 *
 * In Bluetooth builds the ring has a second consumer: when the sink is
 * Bluetooth the DMA plays silence and the A2DP encoder (core 0) drains the
 * ring with audio_pull(). A multicore critical section guards the indices. */
#include <string.h>
#include "audio_i2s.pio.h"
#include "audio_sink.h"
#include "board.h"
#include "config.h"
#include "hal.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/critical_section.h"

/* Lowest rate sent to the DAC. The PCM5102A's BCLK PLL is specified for
 * 32 x fs, but low bit clocks are its weakest case: keeping BCLK at or
 * above 1.024 MHz (32 kHz) stays well clear. VERIFY on hardware with an
 * 8 kHz file; 16000 would also do if the DAC locks there. */
#ifndef DAC_MIN_FS
#define DAC_MIN_FS 32000u
#endif

static int16_t  bufs[AUDIO_NUM_BUFS][AUDIO_BUF_FRAMES * 2] __attribute__((aligned(4)));
static int      lens[AUDIO_NUM_BUFS];
static volatile int head, tail, count;   /* head: next free, tail: oldest queued */
static volatile int tail_off;             /* frames of bufs[tail] already consumed */
static volatile bool playing_real;        /* DMA is on bufs[tail] (not silence) */
static volatile bool paused = true;
static volatile bool sink_bt;
static uint32_t rate = 44100;            /* I2S rate (after upsampling) */
static int      up = 1;                  /* I2S frames per source frame */
static volatile bool out_want, out_on;   /* headphone output unmuted    */
static critical_section_t cs;
static uint32_t silence[256];
static int      dma_ch;
static uint     sm;

static void start_dma(const void *src, uint32_t words)
{
    dma_channel_set_read_addr(dma_ch, src, false);
    dma_channel_set_trans_count(dma_ch, words, true);
}

static void __isr audio_dma_isr(void)
{
    if (!(dma_hw->ints0 & (1u << dma_ch))) return;
    dma_hw->ints0 = 1u << dma_ch;
    critical_section_enter_blocking(&cs);
    if (playing_real) {
        tail = (tail + 1) % AUDIO_NUM_BUFS;
        tail_off = 0;
        count--;
    }
    bool real = count > 0 && !paused && !sink_bt;
    playing_real = real;
    critical_section_exit(&cs);
    if (real) {
        start_dma(bufs[tail] + 2 * tail_off, (uint32_t)(lens[tail] - tail_off));
    } else {
        start_dma(silence, sizeof silence / 4);
    }
}

void audio_init(void)
{
    critical_section_init(&cs);
    uint off = pio_add_program(AUDIO_PIO, &audio_i2s_program);
    sm = (uint)pio_claim_unused_sm(AUDIO_PIO, true);
    pio_gpio_init(AUDIO_PIO, PIN_I2S_DIN);
    pio_gpio_init(AUDIO_PIO, PIN_I2S_BCLK);
    pio_gpio_init(AUDIO_PIO, PIN_I2S_LRCK);

    pio_sm_config c = audio_i2s_program_get_default_config(off);
    sm_config_set_out_pins(&c, PIN_I2S_DIN, 1);
    sm_config_set_sideset_pins(&c, PIN_I2S_BCLK);
    sm_config_set_out_shift(&c, false, true, 32);   /* MSB first, autopull */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(AUDIO_PIO, sm, off, &c);
    pio_sm_set_consecutive_pindirs(AUDIO_PIO, sm, PIN_I2S_DIN, 1, true);
    pio_sm_set_consecutive_pindirs(AUDIO_PIO, sm, PIN_I2S_BCLK, 2, true);
    pio_sm_exec(AUDIO_PIO, sm, pio_encode_jmp(off + audio_i2s_offset_entry_point));
    gpio_init(PIN_DAC_XSMT);                        /* muted until playback */
    gpio_set_dir(PIN_DAC_XSMT, true);
    gpio_put(PIN_DAC_XSMT, 0);
    audio_set_rate(44100);
    pio_sm_set_enabled(AUDIO_PIO, sm, true);

    dma_ch = dma_claim_unused_channel(true);
    dma_channel_config d = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(AUDIO_PIO, sm, true));
    dma_channel_configure(dma_ch, &d, &AUDIO_PIO->txf[sm], silence, 0, false);

    irq_set_exclusive_handler(DMA_IRQ_0, audio_dma_isr);
    dma_channel_set_irq0_enabled(dma_ch, true);
    irq_set_enabled(DMA_IRQ_0, true);
    start_dma(silence, sizeof silence / 4);         /* BCLK runs from now on */
}

void audio_output_enable(bool on) { out_want = on; }

void audio_task(void)
{
    if (out_want != out_on) {
        out_on = out_want;
        gpio_put(PIN_DAC_XSMT, out_on);
    }
}

void audio_shutdown(void)
{
    gpio_put(PIN_DAC_XSMT, 0);
    out_on = false;
    sleep_ms(20);                       /* soft-mute ramp */
}

void audio_set_rate(uint32_t hz)
{
    /* PIO runs at 64 x fs. The fractional divider adds a little jitter that
     * the DAC's PLL tolerates; for 44.1k-family purity run clk_sys at a
     * multiple (see docs/FIRMWARE.md). The player only changes the rate
     * with the ring drained; the DAC is muted while its PLL relocks. */
    if (!hz) return;
    int u;
    for (u = 1; hz * (uint32_t)u < DAC_MIN_FS; u++) {}
    uint32_t r = hz * (uint32_t)u;
    bool live = out_on && r != rate;    /* audible: mute around the change */
    if (live) {
        gpio_put(PIN_DAC_XSMT, 0);
        sleep_ms(10);                   /* soft-mute ramp */
    }
    up = u;
    rate = r;
    float div = (float)clock_get_hz(clk_sys) / (float)(rate * 64u);
    pio_sm_set_clkdiv(AUDIO_PIO, sm, div);
    if (live) {
        sleep_ms(20);                   /* PLL relock (VERIFY) */
        gpio_put(PIN_DAC_XSMT, 1);
    }
}

int16_t *audio_buffer_get(void)
{
    return count < AUDIO_NUM_BUFS ? bufs[head] : NULL;
}

int audio_buffer_frames(void) { return AUDIO_BUF_FRAMES / up; }

void audio_buffer_put(int16_t *buf, int frames)
{
    (void)buf;
    if (frames <= 0) return;
    if (up > 1) {                       /* repeat each frame, back to front */
        uint32_t *w = (uint32_t *)bufs[head];
        for (int i = frames - 1; i >= 0; i--) {
            uint32_t f = w[i];
            for (int k = 0; k < up; k++) w[i * up + k] = f;
        }
        frames *= up;
    }
    lens[head] = frames;
    head = (head + 1) % AUDIO_NUM_BUFS;
    critical_section_enter_blocking(&cs);
    count++;
    critical_section_exit(&cs);
}

int audio_queued_frames(void)
{
    critical_section_enter_blocking(&cs);
    int n = -tail_off;
    for (int i = 0, k = tail; i < count; i++, k = (k + 1) % AUDIO_NUM_BUFS) n += lens[k];
    if (playing_real)
        n -= lens[tail] - tail_off - (int)dma_channel_hw_addr(dma_ch)->transfer_count;
    critical_section_exit(&cs);
    return n < 0 ? 0 : n / up;          /* in source frames */
}

void audio_flush(void)
{
    critical_section_enter_blocking(&cs);
    /* The buffer being played (if any) finishes from memory that may be
     * reused; at most one buffer (23 ms) of stale audio can be heard. */
    if (playing_real) {
        count = 1;                     /* only the playing buffer remains */
        head = (tail + 1) % AUDIO_NUM_BUFS;
    } else {
        count = 0;
        head = tail;
        tail_off = 0;
    }
    critical_section_exit(&cs);
}

void audio_pause(bool p) { paused = p; }

/* ---- Bluetooth sink ---- */
void     audio_set_sink_bt(bool bt) { sink_bt = bt; }
bool     audio_sink_is_bt(void)     { return sink_bt; }
uint32_t audio_rate(void)           { return rate; }

int audio_pull(int16_t *dst, int frames)
{
    int got = 0;
    critical_section_enter_blocking(&cs);
    /* While the DMA still owns bufs[tail] (just after switching sinks),
     * wait for it to finish rather than play that audio twice. */
    if (!paused && !playing_real) {
        while (got < frames && count > 0) {
            int avail = lens[tail] - tail_off;
            int n = frames - got < avail ? frames - got : avail;
            memcpy(dst + 2 * got, bufs[tail] + 2 * tail_off, (size_t)n * 4);
            got += n;
            tail_off += n;
            if (tail_off == lens[tail]) {
                tail_off = 0;
                tail = (tail + 1) % AUDIO_NUM_BUFS;
                count--;
            }
        }
    }
    critical_section_exit(&cs);
    return got;
}
