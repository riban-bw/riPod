/* ESP32-S3 entry point. Same split as the RP2350 build:
 *   core 0: UI, click wheel, display, USB disk mode (app_tick)
 *   core 1: audio decode (player_task) + the I2S feeder task            */
#include <stdio.h>
#include "app.h"
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"
#include "player.h"

void board_init(void);
void clickwheel_init(void);
void usb_init(void);

static TaskHandle_t audio_th;

/* Tremor allocates codebook scratch with alloca() while opening a file, so
 * the decoder task needs a generous stack (internal RAM). */
static void audio_task(void *arg)
{
    (void)arg;
    audio_init();
    for (;;) {
        player_task();
        ulTaskNotifyTake(pdTRUE, 1);     /* new command, or at most 1 tick */
    }
}

void app_main(void)
{
    board_init();
    printf("\n%s boot\n", FW_NAME);

    clickwheel_init();
    usb_init();
    player_init();
    xTaskCreatePinnedToCore(audio_task, "audio", 48 * 1024, NULL, 5, &audio_th, 1);

    app_init();
    for (;;) {
        app_tick();
        xTaskNotifyGive(audio_th);      /* nudge core 1 if a command was posted */
        vTaskDelay(1);
    }
}
