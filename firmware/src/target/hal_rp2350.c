/* Board-level HAL: time, power latch, battery, hold switch, piezo. */
#include "audio_sink.h"
#include "board.h"
#include "hal.h"
#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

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
    /* Set the power latch first (docs/HARDWARE.md 5.3). The wheel's clock
     * edge or VBUS turned the regulator on; PRE makes it stick. */
    gpio_init(PIN_PWR_CLR_N);
    gpio_set_dir(PIN_PWR_CLR_N, true);
    gpio_put(PIN_PWR_CLR_N, 1);
    gpio_init(PIN_PWR_SET_N);
    gpio_set_dir(PIN_PWR_SET_N, true);
    gpio_put(PIN_PWR_SET_N, 0);
    busy_wait_us(10);
    gpio_put(PIN_PWR_SET_N, 1);

    in_pullup(PIN_HOLD);
    in_pullup(PIN_CHG_N);
    gpio_init(PIN_VBUS_DET);
    gpio_set_dir(PIN_VBUS_DET, false);

    gpio_init(PIN_AMP_EN);
    gpio_set_dir(PIN_AMP_EN, true);
    gpio_put(PIN_AMP_EN, 0);

    adc_init();
    adc_gpio_init(PIN_VBAT_ADC);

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

int hal_battery_mv(void)
{
    static int filt;
    adc_select_input(VBAT_ADC_INPUT);
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += adc_read();
    int mv = (int)(sum * 3300u * VBAT_DIVIDER / (16u * 4095u));
    filt = filt ? (filt * 7 + mv) / 8 : mv;    /* smooth out load ripple */
    return filt;
}

bool hal_charging(void)    { return gpio_get(PIN_CHG_N) == 0; }
bool hal_usb_present(void) { return gpio_get(PIN_VBUS_DET); }

/* The headphone amp is off while audio goes to a Bluetooth headset. */
static volatile bool amp_wanted;
void hal_audio_amp(bool on) { amp_wanted = on; board_amp_update(); }
void board_amp_update(void) { gpio_put(PIN_AMP_EN, amp_wanted && !audio_sink_is_bt()); }

void hal_power_off(void)
{
    hal_audio_amp(false);
    sleep_ms(20);
    gpio_put(PIN_PWR_CLR_N, 0);         /* latch cleared: regulator off... */
    sleep_ms(200);                      /* ...unless USB is powering us    */
    gpio_put(PIN_PWR_CLR_N, 1);
    gpio_put(PIN_PWR_SET_N, 0);         /* still alive: re-arm the latch   */
    busy_wait_us(10);
    gpio_put(PIN_PWR_SET_N, 1);
}
