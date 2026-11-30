/* Board-level HAL: time, power latch, battery, hold switch, piezo, USB PHY. */
#include "board.h"
#include "driver/ledc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_private/usb_phy.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal.h"
#include "tusb.h"

#define PIEZO_TIMER   LEDC_TIMER_1
#define PIEZO_CHANNEL LEDC_CHANNEL_1

static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t         adc_cali;
static esp_timer_handle_t        click_timer;

uint32_t hal_millis(void)          { return (uint32_t)(esp_timer_get_time() / 1000); }
void     hal_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
void     hal_dmb(void)             { __sync_synchronize(); }
void     hal_player_yield(void)    { vTaskDelay(1); }   /* core 1 runs the player */

static void out(gpio_num_t pin, int level)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, level);
}

static void in(gpio_num_t pin, bool pullup)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode(pin, pullup ? GPIO_PULLUP_ONLY : GPIO_FLOATING);
}

static void click_off(void *arg)
{
    (void)arg;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL);
}

void board_init(void)
{
    /* Set the power latch first (docs/HARDWARE.md 5.3). The wheel's clock
     * edge or VBUS turned the regulator on; PRE makes it stick. */
    out(PIN_PWR_CLR_N, 1);
    out(PIN_PWR_SET_N, 0);
    esp_rom_delay_us(10);
    gpio_set_level(PIN_PWR_SET_N, 1);

    in(PIN_HOLD, true);
    in(PIN_CHG_N, true);
    in(PIN_VBUS_DET, false);
    out(PIN_AMP_EN, 0);

    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = VBAT_ADC_UNIT };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &adc));
    adc_oneshot_chan_cfg_t ccfg = { .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, VBAT_ADC_CHAN, &ccfg));
    adc_cali_curve_fitting_config_t cal = { .unit_id = VBAT_ADC_UNIT, .chan = VBAT_ADC_CHAN,
                                            .atten = ADC_ATTEN_DB_12,
                                            .bitwidth = ADC_BITWIDTH_DEFAULT };
    if (adc_cali_create_scheme_curve_fitting(&cal, &adc_cali) != ESP_OK) adc_cali = NULL;

    ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                              .timer_num = PIEZO_TIMER, .freq_hz = 4000, .clk_cfg = LEDC_AUTO_CLK };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = { .gpio_num = PIN_PIEZO, .speed_mode = LEDC_LOW_SPEED_MODE,
                                .channel = PIEZO_CHANNEL, .timer_sel = PIEZO_TIMER, .duty = 0 };
    ESP_ERROR_CHECK(ledc_channel_config(&c));
    esp_timer_create_args_t ta = { .callback = click_off, .name = "click" };
    ESP_ERROR_CHECK(esp_timer_create(&ta, &click_timer));
}

/* USB OTG in device mode on the internal PHY, with VBUS sensing so that
 * unplugging is noticed (the board is self-powered from its battery). */
void usb_init(void)
{
    static usb_phy_handle_t phy;
    static const usb_phy_otg_io_conf_t io = USB_PHY_SELF_POWERED_DEVICE(PIN_VBUS_DET);
    usb_phy_config_t cfg = {
        .controller = USB_PHY_CTRL_OTG,
        .target = USB_PHY_TARGET_INT,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .otg_speed = USB_PHY_SPEED_FULL,
        .otg_io_conf = &io,
    };
    ESP_ERROR_CHECK(usb_new_phy(&cfg, &phy));
    tusb_init();
}

bool hal_hold_switch(void)
{
    return gpio_get_level(PIN_HOLD) == (HOLD_ACTIVE_LOW ? 0 : 1);
}

void hal_click(void)
{
    /* ~1.5 ms burst, like the original piezo "tick". */
    ledc_set_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL, 128);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL);
    esp_timer_stop(click_timer);
    esp_timer_start_once(click_timer, 1500);
}

int hal_battery_mv(void)
{
    static int filt;
    int sum = 0, raw;
    for (int i = 0; i < 16; i++) {
        if (adc_oneshot_read(adc, VBAT_ADC_CHAN, &raw) == ESP_OK) sum += raw;
    }
    int mv;
    if (!adc_cali || adc_cali_raw_to_voltage(adc_cali, sum / 16, &mv) != ESP_OK)
        mv = sum / 16 * 3100 / 4095;            /* uncalibrated fallback */
    mv *= VBAT_DIVIDER;
    filt = filt ? (filt * 7 + mv) / 8 : mv;    /* smooth out load ripple */
    return filt;
}

bool hal_charging(void)     { return gpio_get_level(PIN_CHG_N) == 0; }
bool hal_usb_present(void)  { return gpio_get_level(PIN_VBUS_DET); }
void hal_audio_amp(bool on) { gpio_set_level(PIN_AMP_EN, on); }

void hal_power_off(void)
{
    hal_audio_amp(false);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_PWR_CLR_N, 0);   /* latch cleared: regulator off... */
    vTaskDelay(pdMS_TO_TICKS(200));     /* ...unless USB is powering us    */
    gpio_set_level(PIN_PWR_CLR_N, 1);
    gpio_set_level(PIN_PWR_SET_N, 0);   /* still alive: re-arm the latch   */
    esp_rom_delay_us(10);
    gpio_set_level(PIN_PWR_SET_N, 1);
}
