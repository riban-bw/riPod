/* Click wheel receiver: PIO captures 32-bit packets, the CPU validates and
 * decodes them. Resynchronises on an idle gap if a packet is malformed. */
#include <stdio.h>
#include "board.h"
#include "clickwheel.pio.h"
#include "config.h"
#include "hal.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "pico/time.h"

#ifndef WHEEL_SAMPLE_FALLING
#define WHEEL_SAMPLE_FALLING 0
#endif
#ifndef WHEEL_DEBUG
#define WHEEL_DEBUG 0          /* 1: print every raw word on the UART */
#endif

static uint     sm, prog_off;
static int      bad_count;

static void wheel_sm_start(void)
{
    pio_sm_config c = WHEEL_SAMPLE_FALLING
                          ? clickwheel_falling_program_get_default_config(prog_off)
                          : clickwheel_rising_program_get_default_config(prog_off);
    sm_config_set_in_pins(&c, PIN_WHEEL_DATA);
    sm_config_set_in_shift(&c, true, true, 32);      /* right, autopush 32 */
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(WHEEL_PIO, sm, prog_off, &c);
    pio_sm_set_enabled(WHEEL_PIO, sm, true);
}

/* Wait until CLK has not toggled for 300 us (gap between packets). */
static void wait_idle_gap(void)
{
    bool last = gpio_get(PIN_WHEEL_CLK);
    absolute_time_t quiet = make_timeout_time_us(300);
    absolute_time_t give_up = make_timeout_time_ms(50);
    while (!time_reached(quiet) && !time_reached(give_up)) {
        bool v = gpio_get(PIN_WHEEL_CLK);
        if (v != last) { last = v; quiet = make_timeout_time_us(300); }
    }
}

static void resync(void)
{
    pio_sm_set_enabled(WHEEL_PIO, sm, false);
    wait_idle_gap();
    pio_sm_clear_fifos(WHEEL_PIO, sm);
    pio_sm_restart(WHEEL_PIO, sm);
    pio_sm_exec(WHEEL_PIO, sm, pio_encode_jmp(prog_off));
    pio_sm_set_enabled(WHEEL_PIO, sm, true);
}

void clickwheel_init(void)
{
    for (int p = PIN_WHEEL_DATA; p <= PIN_WHEEL_CLK; p++) {
        pio_gpio_init(WHEEL_PIO, p);
        gpio_set_dir(p, false);
        gpio_pull_up(p);
    }
    sm = (uint)pio_claim_unused_sm(WHEEL_PIO, true);
    prog_off = pio_add_program(WHEEL_PIO, WHEEL_SAMPLE_FALLING ? &clickwheel_falling_program
                                                               : &clickwheel_rising_program);
    pio_sm_set_consecutive_pindirs(WHEEL_PIO, sm, PIN_WHEEL_DATA, 2, false);
    wait_idle_gap();
    wheel_sm_start();
}

bool wheel_poll(wheel_raw_t *out)
{
    while (!pio_sm_is_rx_fifo_empty(WHEEL_PIO, sm)) {
        uint32_t p = pio_sm_get(WHEEL_PIO, sm);
#if WHEEL_DEBUG
        printf("wheel %08lx\n", (unsigned long)p);
#endif
        uint32_t pos = (p >> 16) & 0x7F;
        if ((p & 0x800000FFu) != 0x8000001Au || pos >= WHEEL_POSITIONS) {
            if (++bad_count >= 2) { resync(); bad_count = 0; }
            continue;
        }
        bad_count = 0;
        out->buttons = (uint8_t)((p >> 8) & 0x1F);
        out->touched = (p & 0x40000000u) != 0;
        out->pos     = (uint8_t)pos;
        return true;
    }
    return false;
}
