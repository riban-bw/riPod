/* MAX17048 fuel gauge (e.g. Adafruit 5580 breakout) on I2C1. It measures
 * the cell directly and reports state of charge with Maxim's ModelGauge
 * algorithm; no sense resistor and no calibration are needed.
 *
 * Core 0 only. Readings are cached and refreshed at most every 2 s, so
 * the UI can call fuel_gauge_pct() freely. Optional: if the gauge doesn't
 * answer at boot, the HAL falls back to the ADC voltage. */
#include "fuel_gauge.h"
#include <stdio.h>
#include "board.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

#define GAUGE_ADDR      0x36
#define REG_VCELL       0x02    /* 78.125 uV per LSB                 */
#define REG_SOC         0x04    /* high byte: %, low byte: 1/256 %   */
#define REG_VERSION     0x08    /* 0x001x on the MAX17048/9          */
#define I2C_TIMEOUT_US  3000
#define REFRESH_MS      2000

static bool     present;
static int      pct = -1, mv;
static uint32_t read_at;

static bool rd16(uint8_t reg, uint16_t *v)
{
    uint8_t b[2];
    if (i2c_write_timeout_us(GAUGE_I2C, GAUGE_ADDR, &reg, 1, true, I2C_TIMEOUT_US) != 1) return false;
    if (i2c_read_timeout_us(GAUGE_I2C, GAUGE_ADDR, b, 2, false, I2C_TIMEOUT_US) != 2) return false;
    *v = (uint16_t)(b[0] << 8 | b[1]);
    return true;
}

static void refresh(void)
{
    uint16_t soc, vcell;
    if (!rd16(REG_SOC, &soc) || !rd16(REG_VCELL, &vcell)) return;   /* keep the last values */
    int p = (soc + 128) >> 8;                    /* round to whole percent */
    pct = p > 100 ? 100 : p;                     /* it can read a little over 100 */
    mv = (int)((uint32_t)vcell * 78125u / 1000000u);
    read_at = to_ms_since_boot(get_absolute_time());
}

bool fuel_gauge_init(void)
{
    i2c_init(GAUGE_I2C, GAUGE_I2C_HZ);
    gpio_set_function(PIN_GAUGE_SDA, GPIO_FUNC_I2C);   /* pull-ups on the breakout */
    gpio_set_function(PIN_GAUGE_SCL, GPIO_FUNC_I2C);
    uint16_t ver;
    present = rd16(REG_VERSION, &ver) && (ver & 0xFFF0) == 0x0010;
    if (!present) {
        printf("gauge: no MAX17048 at 0x%02x, using the battery voltage\n", GAUGE_ADDR);
        return false;
    }
    refresh();
    return true;
}

static void maybe_refresh(void)
{
    if (present && to_ms_since_boot(get_absolute_time()) - read_at >= REFRESH_MS) refresh();
}

bool fuel_gauge_present(void) { return present; }
int  fuel_gauge_pct(void)     { maybe_refresh(); return present ? pct : -1; }
int  fuel_gauge_mv(void)      { maybe_refresh(); return present ? mv : 0; }
