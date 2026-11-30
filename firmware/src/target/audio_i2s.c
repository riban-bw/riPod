/* I2S output: PIO state machine fed by one DMA channel from a ring of
 * buffers. Runs entirely on core 1 (the DMA IRQ is enabled there). When
 * the ring is empty or paused a silence buffer keeps BCLK/LRCK running so
 * the DAC's PLL stays locked (no pops on resume). */
#include <string.h>
#include "audio_i2s.pio.h"
#include "board.h"
#include "config.h"
#include "hal.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"

static int16_t  bufs[AUDIO_NUM_BUFS][AUDIO_BUF_FRAMES * 2] __attribute__((aligned(4)));
static int      lens[AUDIO_NUM_BUFS];
static volatile int head, tail, count;   /* head: next free, tail: oldest queued */
static volatile bool playing_real;        /* DMA is on bufs[tail] (not silence) */
static volatile bool paused = true;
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
    if (playing_real) {
        tail = (tail + 1) % AUDIO_NUM_BUFS;
        count--;
    }
    if (count > 0 && !paused) {
        playing_real = true;
        start_dma(bufs[tail], (uint32_t)lens[tail]);
    } else {
        playing_real = false;
        start_dma(silence, sizeof silence / 4);
    }
}

void audio_init(void)
{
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
    start_dma(silence, sizeof silence / 4);
}

void audio_set_rate(uint32_t hz)
{
    /* PIO runs at 64 x fs. The fractional divider adds a little jitter that
     * the PCM5102A's PLL tolerates; for 44.1k-family purity run clk_sys at a
     * multiple (see docs/FIRMWARE.md). */
    float div = (float)clock_get_hz(clk_sys) / (float)(hz * 64u);
    pio_sm_set_clkdiv(AUDIO_PIO, sm, div);
}

int16_t *audio_buffer_get(void)
{
    return count < AUDIO_NUM_BUFS ? bufs[head] : NULL;
}

void audio_buffer_put(int16_t *buf, int frames)
{
    (void)buf;
    if (frames <= 0) return;
    lens[head] = frames;
    head = (head + 1) % AUDIO_NUM_BUFS;
    uint32_t s = save_and_disable_interrupts();
    count++;
    restore_interrupts(s);
}

int audio_queued_frames(void)
{
    uint32_t s = save_and_disable_interrupts();
    int n = 0;
    for (int i = 0, k = tail; i < count; i++, k = (k + 1) % AUDIO_NUM_BUFS) n += lens[k];
    if (playing_real) n -= lens[tail] - (int)dma_channel_hw_addr(dma_ch)->transfer_count;
    restore_interrupts(s);
    return n < 0 ? 0 : n;
}

void audio_flush(void)
{
    uint32_t s = save_and_disable_interrupts();
    /* The buffer being played (if any) finishes from memory that may be
     * reused; at most one buffer (23 ms) of stale audio can be heard. */
    if (playing_real) {
        count = 1;                     /* only the playing buffer remains */
        head = (tail + 1) % AUDIO_NUM_BUFS;
    } else {
        count = 0;
        head = tail;
    }
    restore_interrupts(s);
}

void audio_pause(bool p) { paused = p; }
