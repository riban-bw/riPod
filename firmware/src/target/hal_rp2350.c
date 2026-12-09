/* Board-level HAL for the Pimoroni Pico LiPo 2 XL W: time, peripheral
 * power, deep sleep, battery, USB, hold switch and piezo.
 *
 * Power (docs/HARDWARE.md section 5.2):
 *   - The board's own power button and latch switch the battery on and off.
 *     Leave it on; it is only a master switch for storage and shipping.
 *   - "Off" (hold PLAY) is RP2350 deep sleep: POWMAN state P1.7 with only
 *     the always-on domain powered, woken by the click wheel's CLK line.
 *     The 3V3 rail and the wheel stay powered. The display, microSD card
 *     DAC and headphone amp are on a P-MOSFET switch (PIN_PERIPH_EN_N) that is turned
 *     off first, and the radio is shut down. Waking reboots the firmware,
 *     which resumes where it left off.
 *   - Charging is done by the board's MCP73831 whenever USB is plugged in,
 *     awake or asleep. Its STAT pin is wired to GP26 (charging / charged);
 *     without it the firmware guesses from the battery voltage on GP43,
 *     which is also what the battery level comes from. */
#include "audio_sink.h"
#include "board.h"
#include "usb_reset.h"
#include "hal.h"
#include "target.h"
#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "hardware/powman.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

/* Without the STAT wire: battery at or above this while on USB counts as
 * charged (the MCP73831 holds 4.20 V in its constant-voltage phase). */
#define CHG_FULL_MV 4150

uint32_t hal_millis(void)          { return to_ms_since_boot(get_absolute_time()); }
void     hal_delay_ms(uint32_t ms) { sleep_ms(ms); }
void     hal_dmb(void)             { __dmb(); }
void     hal_player_yield(void)    { tight_loop_contents(); }  /* core 1 runs the player */

static void in_pullup(uint pin)
{
    gpio_init(pin);
    gpio_set_dir(pin, false);
    gpio_pull_up(pin);
}

void board_init(void)
{
    /* Keep the DAC muted, then power the peripherals. */
    gpio_init(PIN_DAC_XSMT);
    gpio_set_dir(PIN_DAC_XSMT, true);
    gpio_put(PIN_DAC_XSMT, 0);
    gpio_init(PIN_PERIPH_EN_N);
    gpio_set_dir(PIN_PERIPH_EN_N, true);
    gpio_put(PIN_PERIPH_EN_N, 0);
    sleep_ms(5);                          /* rail and card power-up */

    in_pullup(PIN_HOLD);

    adc_init();
    adc_gpio_init(PIN_VBAT_SENSE);

#if CHG_STAT_WIRED
    gpio_init(PIN_CHG_STAT);              /* driven by the 12k / 20k divider */
    gpio_set_dir(PIN_CHG_STAT, false);
    gpio_disable_pulls(PIN_CHG_STAT);
#endif

    gpio_set_function(PIN_PIEZO, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(PIN_PIEZO);
    pwm_set_clkdiv(slice, 75.0f);              /* 2 MHz count clock     */
    pwm_set_wrap(slice, 499);                  /* 4 kHz tone            */
    pwm_set_gpio_level(PIN_PIEZO, 0);
    pwm_set_enabled(slice, true);
}

bool hal_hold_switch(void)
{
    return gpio_get(PIN_HOLD) == (HOLD_ACTIVE_LOW ? 0 : 1);
}

static int64_t click_off(alarm_id_t id, void *u)
{
    (void)id; (void)u;
    pwm_set_gpio_level(PIN_PIEZO, 0);
    return 0;
}

void hal_click(void)
{
    /* ~1.5 ms burst, like the original piezo "tick". */
    pwm_set_gpio_level(PIN_PIEZO, 250);
    add_alarm_in_us(1500, click_off, NULL, true);
}

/* ---- battery, USB, charging ---- */

static int vbat_filt;

int hal_battery_mv(void)
{
    /* GP43 sees VBAT / 3 (1M5 / 750k on the board, switched by 3V3). */
    adc_select_input(VBAT_ADC_INPUT);
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    int mv = (int)(sum * 3300u * VBAT_DIVIDER / (16u * 4095u));
    vbat_filt = vbat_filt ? (vbat_filt * 7 + mv) / 8 : mv;   /* smooth out load ripple */
    return vbat_filt;
}

/* VBUS sense is on the radio's WL_GPIO2, so it needs the CYW43 running.
 * Each read is an SPI transaction to the radio: cache it. Core 0 only. */
bool hal_usb_present(void)
{
    static bool     usb;
    static uint32_t read_at;
    static bool     read_once;
    if (!bt_radio_ok()) return false;
    uint32_t now = hal_millis();
    if (!read_once || now - read_at >= 250) {
        usb = cyw43_arch_gpio_get(CYW43_WL_GPIO_VBUS_PIN);
        read_at = now;
        read_once = true;
    }
    return usb;
}

int hal_battery_pct(void) { return -1; }   /* no fuel gauge: the UI uses the voltage */

/* With the STAT wire, the charger says so: low = charging. (STAT is also
 * low without USB, hence the VBUS check.) Without it, infer charging from
 * USB power and the battery voltage, with hysteresis. */
bool hal_charging(void)
{
    if (!hal_usb_present()) return false;
#if CHG_STAT_WIRED
    return gpio_get(PIN_CHG_STAT) == 0;
#else
    static bool chg;
    int mv = vbat_filt ? vbat_filt : hal_battery_mv();
    if (mv >= CHG_FULL_MV) chg = false;
    else if (mv < CHG_FULL_MV - 50) chg = true;
    return chg;
#endif
}

/* ---- headphone output ---- */

/* Muted while audio goes to a Bluetooth headset. */
static volatile bool amp_wanted;
void hal_audio_amp(bool on) { amp_wanted = on; board_amp_update(); }
void board_amp_update(void) { audio_output_enable(amp_wanted && !audio_sink_is_bt()); }

/* ---- deep sleep ---- */

/* Every pin that leads to the switched peripheral rail (plus the backlight
 * and piezo drivers): made high-impedance before the rail goes off, so
 * nothing back-powers through them. External resistors hold the MOSFET
 * gates off. */
static const uint8_t periph_pins[] = {
    PIN_LCD_SCK, PIN_LCD_MOSI, PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_RST, PIN_LCD_BL,
    PIN_SD_SCK, PIN_SD_MOSI, PIN_SD_MISO, PIN_SD_CS,
    PIN_I2S_DIN, PIN_I2S_BCLK, PIN_I2S_LRCK, PIN_DAC_XSMT,
    PIN_PIEZO,
};

static void __attribute__((noreturn)) sleep_until_wheel(void)
{
    /* P1.7: everything but the always-on domain off. On wake the chip
     * boots normally (P0.3: switched core and XIP cache on). */
    powman_timer_start();
    powman_set_debug_power_request_ignored(true);    /* sleep even with SWD attached */
    powman_power_state off = POWMAN_POWER_STATE_NONE;
    powman_power_state on  = POWMAN_POWER_STATE_NONE;
    on = powman_power_state_with_domain_on(on, POWMAN_POWER_DOMAIN_SWITCHED_CORE);
    on = powman_power_state_with_domain_on(on, POWMAN_POWER_DOMAIN_XIP_CACHE);

    /* The wheel's CLK idles high (47k pull-up) and pulses low while the
     * wheel is touched or pressed: wake on its falling edge. */
    gpio_init(PIN_WHEEL_CLK);
    gpio_set_dir(PIN_WHEEL_CLK, false);
    powman_enable_gpio_wakeup(0, PIN_WHEEL_CLK, true, false);

    if (powman_configure_wakeup_state(off, on)) {
        for (int i = 0; i < 4; i++) powman_hw->boot[i] = 0;   /* cold boot on wake */
        powman_set_power_state(off);
    }
    for (;;) __wfi();
}

/* Restart into the bootrom's USB bootloader (the RP2350 drive and
 * PICOBOOT), or into the firmware. The reset puts every pin back to its
 * default, which turns the peripheral rail and the backlight off. */
/* Stops the audio core and the radio before any restart. Core 1 watches
 * core 0 (diag.c) and is stopped here, so the hardware watchdog takes
 * over: if anything from here on hangs, the board restarts anyway (into
 * the firmware), and the log shows a watchdog restart after "reboot". */
void hal_reboot_prepare(void)
{
    watchdog_enable(5000, true);
    hal_audio_amp(false);
    multicore_reset_core1();
    audio_shutdown();
    if (bt_radio_ok()) cyw43_arch_deinit();
}

void hal_reboot(bool bootloader)
{
    hal_reboot_prepare();
    printf("reboot%s\n", bootloader ? " to the USB bootloader" : "");
    uart_tx_wait_blocking(uart0);
    if (bootloader) rom_reset_usb_boot_extra(-1, usb_reset_disable_mask(), false);
    watchdog_reboot(0, 0, 0);
    for (;;) tight_loop_contents();
}

void hal_power_off(void)
{
    hal_audio_amp(false);
    /* Stop the audio core (I2S DMA), then mute the DAC. */
    multicore_reset_core1();
    audio_shutdown();
    if (bt_radio_ok()) cyw43_arch_deinit();          /* WL_ON low */

    for (unsigned i = 0; i < sizeof periph_pins; i++) {
        gpio_init(periph_pins[i]);                    /* SIO input */
        gpio_disable_pulls(periph_pins[i]);
    }
    gpio_put(PIN_PERIPH_EN_N, 1);                     /* display, SD, DAC, amp off */

    uart_tx_wait_blocking(uart0);
    sleep_until_wheel();
}
