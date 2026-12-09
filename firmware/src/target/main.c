/* Entry point (Pimoroni Pico LiPo 2 XL W, RP2350B).
 *   core 0: UI, click wheel, display, USB disk mode, Bluetooth (app_tick)
 *   core 1: audio decode, I2S DMA and codec control (player_task)       */
#include <stdio.h>
#include "app.h"
#include "audio_sink.h"
#include "board.h"
#include "config.h"
#include "diag.h"
#include "hal.h"
#include "input.h"
#include "player.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "sd.h"
#include "target.h"
#include "tusb.h"
#include "usb_fwdisk.h"

/* Tremor allocates codebook scratch with alloca() while opening a file, so
 * the decoder core needs a generous stack. */
static uint32_t core1_stack[48 * 1024 / 4];

/* Core 0 needs about 16 KB (library directory walk + UI), more than the
 * 4 KB scratch bank the SDK's linker script gives it, so main() moves it
 * here. Stack limit checking (MSPLIM) is off, which crt0 guarantees. */
static uint32_t core0_stack[16 * 1024 / 4] __attribute__((aligned(8)));

static void core1_main(void)
{
    /* BTstack saves link keys to flash from core 0; this lets it pause
     * core 1 safely while it does (a short audio dropout while pairing). */
    flash_safe_execute_core_init();
    audio_init();                 /* DMA IRQ is bound to this core */
    for (;;) {
        player_task();
        audio_task();             /* headphone mute/unmute (DAC XSMT) */
        diag_watch();             /* is core 0 still going?           */
        /* Wake on the audio DMA IRQ or a new command; at most 1 ms. */
        best_effort_wfe_or_timeout(make_timeout_time_ms(1));
    }
}

/* MENU + SELECT held while the player wakes up (or is switched on) asks
 * for a firmware update. Checked right after the wheel and USB start and
 * before anything else, so it still works if a bad update breaks the
 * player, Bluetooth or the UI. With a computer attached the board goes
 * straight into the USB bootloader; otherwise the UI waits for one. */
#define UPDATE_COMBO (BTN_MENU | BTN_SELECT)

static bool update_combo_held(void)
{
    wheel_raw_t r;
    uint8_t buttons = 0;
    bool seen = false;
    absolute_time_t end = make_timeout_time_ms(300);
    while (!time_reached(end))
        while (wheel_poll(&r)) { buttons = r.buttons; seen = true; }
    return seen && (buttons & UPDATE_COMBO) == UPDATE_COMBO;
}

static bool usb_host_within(uint32_t ms)
{
    absolute_time_t end = make_timeout_time_ms(ms);
    while (!time_reached(end)) {
        tud_task_ext(1000, false);
        if (tud_mounted()) return true;
    }
    return false;
}

static void __attribute__((noreturn)) core0_main(void)
{
    board_init();
    fwflash_init();               /* XIP windows: before BTstack reads flash */
    stdio_uart_init_full(uart0, 115200, PIN_UART_TX, PIN_UART_RX);
    diag_init();                  /* the log (LOG.TXT), core 0's watchdog */
    fwdisk_init();
    printf("\n" FW_NAME " boot\n");

    clickwheel_init();
    tusb_init();
    bool update = update_combo_held();
    if (update) {
        printf("update combo held\n");
        if (usb_host_within(1500)) hal_reboot(true);
    }
    player_init();
    /* Before core 1 starts, so the radio's PIO/DMA claims and the audio
     * driver's never race. BTstack is then serviced on core 0. */
    bt_init();
    multicore_launch_core1_with_stack(core1_main, core1_stack, sizeof core1_stack);

    app_init();
    if (update) app_firmware_update();
    for (;;) {
        diag_beat();
        app_tick();
        __sev();                  /* nudge core 1 if a command was posted */
        sleep_us(500);
    }
}

int main(void)
{
    /* Switch to the big stack and never come back (nothing on the old
     * stack is used again). Interrupts on core 0 use this stack too. */
    __asm volatile("msr msp, %0\n\tbx %1"
                   :
                   : "r"(core0_stack + sizeof core0_stack / sizeof core0_stack[0]),
                     "r"(core0_main));
    __builtin_unreachable();
}
