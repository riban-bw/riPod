/* RP2350 entry point.
 *   core 0: UI, click wheel, display, USB disk mode (app_tick)
 *   core 1: audio decode + I2S DMA (player_task)                         */
#include <stdio.h>
#include "app.h"
#include "board.h"
#include "config.h"
#include "hal.h"
#include "player.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "sd.h"
#include "tusb.h"
#if BLUETOOTH
#include "pico/flash.h"
void bt_init(void);
#endif

void board_init(void);
void clickwheel_init(void);

/* Tremor allocates codebook scratch with alloca() while opening a file, so
 * the decoder core needs a generous stack. */
static uint32_t core1_stack[48 * 1024 / 4];

static void core1_main(void)
{
#if BLUETOOTH
    /* BTstack saves link keys to flash from core 0; this lets it pause
     * core 1 safely while it does (a short audio dropout while pairing). */
    flash_safe_execute_core_init();
#endif
    audio_init();                 /* DMA IRQ is bound to this core */
    for (;;) {
        player_task();
        /* Wake on the audio DMA IRQ or a new command; at most 1 ms. */
        best_effort_wfe_or_timeout(make_timeout_time_ms(1));
    }
}

int main(void)
{
    board_init();
    stdio_uart_init_full(uart0, 115200, PIN_UART_TX, PIN_UART_RX);
    printf("\n" FW_NAME " boot\n");

    clickwheel_init();
    tusb_init();
    player_init();
#if BLUETOOTH
    /* Before core 1 starts, so the radio's PIO/DMA claims and the audio
     * driver's never race. BTstack is then serviced on core 0. */
    bt_init();
#endif
    multicore_launch_core1_with_stack(core1_main, core1_stack, sizeof core1_stack);

    app_init();
    for (;;) {
        app_tick();
        __sev();                  /* nudge core 1 if a command was posted */
        sleep_us(500);
    }
}
