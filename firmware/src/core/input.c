#include "input.h"
#include "config.h"

#define QLEN 32
static event_t q[QLEN];
static int qh, qt;

static uint8_t  btn_state;
static uint32_t btn_down_at[5], btn_last_rep[5];
static bool     btn_hold_fired[5];

static bool     was_touched;
static int      last_pos, accum;
static uint32_t last_step_at;
static int      speed;            /* recent steps-per-burst estimate */

static void push(ev_type_t t, uint8_t btn, int delta, int raw, uint32_t held)
{
    int n = (qh + 1) % QLEN;
    if (n == qt) return;          /* drop when full */
    q[qh] = (event_t){ t, btn, (int16_t)delta, (int16_t)raw, held };
    qh = n;
}

void input_reset(void)
{
    qh = qt = 0;
    btn_state = 0;
    was_touched = false;
    accum = 0;
}

void input_feed(const wheel_raw_t *r, uint32_t now)
{
    uint8_t changed = btn_state ^ r->buttons;
    for (int i = 0; i < 5; i++) {
        uint8_t b = 1u << i;
        if (!(changed & b)) continue;
        if (r->buttons & b) {
            btn_down_at[i] = btn_last_rep[i] = now;
            btn_hold_fired[i] = false;
            push(EV_PRESS, b, 0, 0, 0);
        } else {
            uint32_t held = now - btn_down_at[i];
            push(EV_RELEASE, b, 0, 0, held);
            if (!btn_hold_fired[i]) push(EV_CLICK, b, 0, 0, held);
        }
    }
    btn_state = r->buttons;

    /* Ignore wheel motion while a button is physically pressed: pressing
     * the ring flexes it and produces spurious position changes. */
    if (r->touched && !r->buttons) {
        if (was_touched) {
            int d = (int)r->pos - last_pos;
            if (d > WHEEL_POSITIONS / 2)  d -= WHEEL_POSITIONS;
            if (d < -WHEEL_POSITIONS / 2) d += WHEEL_POSITIONS;
            if (WHEEL_INVERT) d = -d;
            accum += d;
            int steps = accum / WHEEL_UNITS_PER_STEP;
            if (steps) {
                accum -= steps * WHEEL_UNITS_PER_STEP;
                /* Acceleration: fast continuous spinning multiplies steps. */
                uint32_t dt = now - last_step_at;
                last_step_at = now;
                if (dt < 60) speed = speed < 40 ? speed + 1 : 40;
                else speed = 0;
                int mul = speed > 30 ? 8 : speed > 20 ? 4 : speed > 10 ? 2 : 1;
                push(EV_SCROLL, 0, steps * mul, steps, 0);
            }
        }
        last_pos = r->pos;
        was_touched = true;
    } else if (!r->touched) {
        was_touched = false;
        accum = 0;
        speed = 0;
    }
}

void input_tick(uint32_t now)
{
    for (int i = 0; i < 5; i++) {
        if (!(btn_state & (1u << i))) continue;
        uint32_t held = now - btn_down_at[i];
        if (!btn_hold_fired[i] && held >= BTN_HOLD_MS) {
            btn_hold_fired[i] = true;
            btn_last_rep[i] = now;
            push(EV_HOLD, 1u << i, 0, 0, held);
        } else if (btn_hold_fired[i] && now - btn_last_rep[i] >= BTN_REPEAT_MS) {
            btn_last_rep[i] = now;
            push(EV_REPEAT, 1u << i, 0, 0, held);
        }
    }
}

bool input_get(event_t *ev)
{
    if (qt == qh) return false;
    *ev = q[qt];
    qt = (qt + 1) % QLEN;
    return true;
}
