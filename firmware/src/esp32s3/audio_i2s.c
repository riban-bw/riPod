/* I2S output to the PCM5102A. The player fills a ring of buffers exactly as
 * on the RP2350; a feeder task on core 1 copies them into the I2S driver's
 * DMA buffers. With auto_clear the DMA sends zeros whenever nothing is
 * queued or playback is paused, so BCLK/LRCK keep running and the DAC's PLL
 * stays locked (no pops on resume). */
#include <string.h>
#include "board.h"
#include "config.h"
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"

#define DMA_DESC   6
#define DMA_FRAMES 256              /* 6 x 256 frames = 35 ms at 44.1 kHz */

/* The ring may live in PSRAM: the feeder copies it into internal DMA memory. */
EXT_RAM_BSS_ATTR static int16_t bufs[AUDIO_NUM_BUFS][AUDIO_BUF_FRAMES * 2];
static int      lens[AUDIO_NUM_BUFS];
static volatile int head, tail, count;    /* head: next free, tail: oldest queued */
static volatile bool paused = true;
static volatile bool writing;             /* feeder is copying bufs[tail] */
static volatile uint32_t dma_written, dma_sent;   /* frames handed to / sent by DMA */
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static i2s_chan_handle_t tx;
static TaskHandle_t feeder;

static bool IRAM_ATTR on_sent(i2s_chan_handle_t h, i2s_event_data_t *e, void *u)
{
    (void)h; (void)u;
    uint32_t frames = (uint32_t)e->size / 4;
    portENTER_CRITICAL_ISR(&mux);
    uint32_t pending = dma_written - dma_sent;     /* zero blocks don't count */
    dma_sent += frames < pending ? frames : pending;
    portEXIT_CRITICAL_ISR(&mux);
    return false;
}

static void feeder_task(void *arg)
{
    (void)arg;
    for (;;) {
        portENTER_CRITICAL(&mux);
        bool go = count > 0 && !paused;
        writing = go;
        int t = tail;
        portEXIT_CRITICAL(&mux);
        if (!go) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
            continue;
        }
        size_t done;
        i2s_channel_write(tx, bufs[t], (size_t)lens[t] * 4, &done, portMAX_DELAY);
        portENTER_CRITICAL(&mux);
        dma_written += (uint32_t)lens[t];
        tail = (t + 1) % AUDIO_NUM_BUFS;
        count--;
        writing = false;
        portEXIT_CRITICAL(&mux);
    }
}

void audio_init(void)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = DMA_DESC;
    cc.dma_frame_num = DMA_FRAMES;
    cc.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&cc, &tx, NULL));

    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = PIN_I2S_BCLK,
            .ws = PIN_I2S_LRCK,
            .dout = PIN_I2S_DIN,
            .din = I2S_GPIO_UNUSED,
        },
    };
    sc.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;   /* BCLK = 64 fs, as on the RP2350 */
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &sc));

    i2s_event_callbacks_t cb = { .on_sent = on_sent };
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(tx, &cb, NULL));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));

    /* Higher priority than the decoder, on the same core. */
    xTaskCreatePinnedToCore(feeder_task, "i2s", 4096, NULL, 10, &feeder, 1);
}

void audio_set_rate(uint32_t hz)
{
    /* Called by the player only when everything queued has played. */
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(hz);
    i2s_channel_disable(tx);
    i2s_channel_reconfig_std_clock(tx, &clk);
    i2s_channel_enable(tx);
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
    portENTER_CRITICAL(&mux);
    count++;
    portEXIT_CRITICAL(&mux);
    xTaskNotifyGive(feeder);
}

int audio_queued_frames(void)
{
    portENTER_CRITICAL(&mux);
    int n = 0;
    for (int i = 0, k = tail; i < count; i++, k = (k + 1) % AUDIO_NUM_BUFS) n += lens[k];
    n += (int)(dma_written - dma_sent);
    portEXIT_CRITICAL(&mux);
    return n;
}

void audio_flush(void)
{
    portENTER_CRITICAL(&mux);
    /* The feeder may be copying bufs[tail] right now: keep that one and
     * drop the rest. Audio already in the DMA ring (at most 35 ms) still
     * plays out. */
    if (writing) {
        count = 1;
        head = (tail + 1) % AUDIO_NUM_BUFS;
    } else {
        count = 0;
        head = tail;
    }
    dma_sent = dma_written;
    portEXIT_CRITICAL(&mux);
}

void audio_pause(bool p)
{
    paused = p;
    if (!p) xTaskNotifyGive(feeder);
}
