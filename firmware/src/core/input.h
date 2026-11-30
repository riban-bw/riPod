/* Converts raw click-wheel packets into UI events. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hal.h"

/* Button bits = (wheel packet >> 8) & 0x1F */
enum {
    BTN_SELECT = 0x01,   /* centre      */
    BTN_NEXT   = 0x02,   /* right  >>|  */
    BTN_PREV   = 0x04,   /* left   |<<  */
    BTN_PLAY   = 0x08,   /* bottom >||  */
    BTN_MENU   = 0x10,   /* top  MENU   */
};

typedef enum {
    EV_SCROLL,           /* delta = accelerated steps, raw = unaccelerated  */
    EV_PRESS,
    EV_RELEASE,
    EV_CLICK,            /* released before BTN_HOLD_MS                     */
    EV_HOLD,             /* fired once at BTN_HOLD_MS                       */
    EV_REPEAT,           /* every BTN_REPEAT_MS while held after EV_HOLD    */
} ev_type_t;

typedef struct {
    ev_type_t type;
    uint8_t   btn;
    int16_t   delta, raw;
    uint32_t  held_ms;
} event_t;

void input_feed(const wheel_raw_t *raw, uint32_t now);
void input_tick(uint32_t now);
bool input_get(event_t *ev);
void input_reset(void);
