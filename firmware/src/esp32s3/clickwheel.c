/* Click wheel receiver. The ESP32-S3 has no PIO, so each CLK edge raises a
 * GPIO interrupt that samples DATA. Packets are framed by the idle gap
 * between them: any edge after a gap of WHEEL_GAP_US starts a new word, so
 * a glitch costs at most one packet.
 *
 * The interrupt costs roughly 1-2 us per edge at 240 MHz. That is ample if
 * the wheel clocks at tens of kHz; measure the real CLK rate
 * (docs/HARDWARE.md 7.1) before relying on this. */
#include <stdio.h>
#include "board.h"
#include "config.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "hal.h"
#include "hal/gpio_ll.h"
#include "sdkconfig.h"
#include "soc/gpio_struct.h"

#ifndef WHEEL_SAMPLE_FALLING
#define WHEEL_SAMPLE_FALLING 0
#endif
#ifndef WHEEL_DEBUG
#define WHEEL_DEBUG 0          /* 1: print every raw word on the console */
#endif
#ifndef WHEEL_GAP_US
#define WHEEL_GAP_US 300
#endif

#define WQ 32
static volatile uint32_t wq[WQ];
static volatile unsigned wq_head, wq_tail;
static uint32_t word, last_edge, gap_cycles;
static unsigned nbits;

static void IRAM_ATTR wheel_isr(void *arg)
{
    (void)arg;
    uint32_t now = esp_cpu_get_cycle_count();
    uint32_t bit = (uint32_t)gpio_ll_get_level(&GPIO, PIN_WHEEL_DATA);
    if (now - last_edge > gap_cycles) { word = 0; nbits = 0; }
    last_edge = now;
    word |= bit << nbits;                 /* LSB first */
    if (++nbits == 32) {
        unsigned n = (wq_head + 1) % WQ;
        if (n != wq_tail) { wq[wq_head] = word; wq_head = n; }
        word = 0;
        nbits = 0;
    }
}

void clickwheel_init(void)
{
    gap_cycles = (uint32_t)WHEEL_GAP_US * CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_WHEEL_DATA) | (1ULL << PIN_WHEEL_CLK),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_intr_type(PIN_WHEEL_CLK, WHEEL_SAMPLE_FALLING ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE);
    /* Called from app_main, so the interrupt lands on core 0 (UI), where
     * wheel_poll() also runs. */
    ESP_ERROR_CHECK(gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_WHEEL_CLK, wheel_isr, NULL));
}

bool wheel_poll(wheel_raw_t *out)
{
    while (wq_tail != wq_head) {
        uint32_t p = wq[wq_tail];
        wq_tail = (wq_tail + 1) % WQ;
#if WHEEL_DEBUG
        printf("wheel %08lx\n", (unsigned long)p);
#endif
        uint32_t pos = (p >> 16) & 0x7F;
        if ((p & 0x800000FFu) != 0x8000001Au || pos >= WHEEL_POSITIONS) continue;
        out->buttons = (uint8_t)((p >> 8) & 0x1F);
        out->touched = (p & 0x40000000u) != 0;
        out->pos     = (uint8_t)pos;
        return true;
    }
    return false;
}
