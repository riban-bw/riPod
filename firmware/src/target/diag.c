/* Diagnostics without a serial adapter.
 *
 * The log: everything printed (printf, on either core) also goes into an
 * 8 KB ring in RAM that crt0 doesn't clear, so it survives a watchdog
 * restart. The RIPOD-FW drive shows it as LOG.TXT (usb_fwdisk.c). A power
 * cut loses it.
 *
 * Core 0's watchdog: core 0 counts "beats" while it makes progress. If
 * none come for STALL_MS, core 1 rings a doorbell, a top-priority
 * interrupt on core 0, which logs where core 0 was (the PC and LR it
 * interrupted) and restarts the board. Core 1 is often woken by a timer
 * interrupt that runs on core 0, so the doorbell tends to land in some
 * interrupt handler rather than in the stuck code: then core 0 lets it go
 * and core 1 rings again, every RING_MS, until one lands outside any
 * handler (or BELL_TRIES did not). If core 0 has interrupts off the
 * doorbell stays pending, and core 1 logs that and restarts. A HardFault on
 * either core is logged and restarted the same way, so a crash leaves a
 * record instead of a dead board. Look the addresses up with
 *   arm-none-eabi-addr2line -fe build/ripod.elf <pc> <lr>               */
#include "diag.h"
#include <string.h>
#include "hardware/irq.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/platform.h"
#include "pico/stdio/driver.h"
#include "pico/stdlib.h"

#define LOG_SIZE  8192u
#define LOG_MAGIC 0x474F4C52u          /* "RLOG" */
#define STALL_MS  20000u               /* longer than any wait core 0 makes */
#define RING_MS   10u
#define BELL_TRIES 100

typedef struct {
    uint32_t magic, head, len, boots;
    char     buf[LOG_SIZE];
} ring_t;
static ring_t __uninitialized_ram(ring);

volatile uint32_t diag_beats;
static int bell = -1;

void diag_beat(void)
{
    if (get_core_num() == 0) diag_beats++;
}

/* ---- the ring ---- */

static void log_putc(char c)
{
    ring.buf[ring.head] = c;
    ring.head = (ring.head + 1) % LOG_SIZE;
    if (ring.len < LOG_SIZE) ring.len++;
}

static void log_str(const char *s) { while (*s) log_putc(*s++); }

static void log_hex(uint32_t v)
{
    for (int i = 28; i >= 0; i -= 4) log_putc("0123456789abcdef"[(v >> i) & 15]);
}

static void log_dec(uint32_t v)
{
    char d[10];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) log_putc(d[--n]);
}

static void log_out(const char *s, int n) { while (n-- > 0) log_putc(*s++); }

static stdio_driver_t log_driver = { .out_chars = log_out };

uint32_t diag_log_size(void) { return ring.len; }

void diag_log_read(uint32_t off, char *out, uint32_t n)
{
    uint32_t start = (ring.head + LOG_SIZE - ring.len) % LOG_SIZE;
    for (uint32_t i = 0; i < n; i++)
        out[i] = off + i < ring.len ? ring.buf[(start + off + i) % LOG_SIZE] : '\n';
}

/* ---- stuck core 0, faults ---- */

static void __attribute__((noreturn)) restart(void)
{
    watchdog_reboot(0, 0, 10);
    for (;;) tight_loop_contents();
}

#define EXC_RETURN_THREAD 0x8u         /* EXC_RETURN.Mode: back to thread mode */

/* frame: the exception frame the interrupted code's registers were pushed
 * to (r0-r3, r12, lr, pc, xpsr). kind 0: doorbell (core 0 stuck), 1: fault.
 * Entered by a branch from the vector, so returning returns from the
 * exception: the doorbell does, to wait for a better sample. */
void __attribute__((used)) diag_report(const uint32_t *frame, uint32_t exc_return, uint32_t kind)
{
    static int tries;
    bool in_handler = !(exc_return & EXC_RETURN_THREAD);
    if (!kind) {
        multicore_doorbell_clear_current_core((uint)bell);
        if (in_handler && ++tries < BELL_TRIES) return;
    }
    log_str(kind ? "\n*** HardFault on core " : "\n*** core 0 stuck for ");
    if (kind) log_dec(get_core_num());
    else { log_dec(STALL_MS / 1000); log_str(" s"); }
    if (in_handler) log_str(", in an interrupt");
    uintptr_t f = (uintptr_t)frame;
    if (f >= SRAM_BASE && f + 32 <= SRAM_END) {          /* a sane stack */
        log_str(": pc ");
        log_hex(frame[6]);
        log_str(" lr ");
        log_hex(frame[5]);
    }
    if (kind) {
        log_str(" cfsr ");
        log_hex(*(volatile uint32_t *)0xE000ED28);
        log_str(" bfar ");
        log_hex(*(volatile uint32_t *)0xE000ED38);
    }
    log_str("\n*** restarting\n");
    restart();
}

/* Both entries find the stack the frame went to (EXC_RETURN bit 2) and go
 * on in C, with EXC_RETURN still in lr. */
__attribute__((naked, used)) static void exc_common(void)
{
    __asm volatile(
        "mov  r1, lr\n"
        "tst  r1, #4\n"
        "ite  eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "b    diag_report\n");
}

__attribute__((naked)) static void bell_isr(void)
{
    __asm volatile("movs r2, #0\n b exc_common\n");
}

__attribute__((naked)) void isr_hardfault(void)     /* replaces crt0's breakpoint */
{
    __asm volatile("movs r2, #1\n b exc_common\n");
}

void diag_watch(void)
{
    static uint32_t seen, since, rung_at;
    static bool started, rung;
    if (bell < 0) return;
    uint32_t now = to_ms_since_boot(get_absolute_time()), b = diag_beats;
    if (!started || b != seen) {
        started = true;
        seen = b;
        since = now;
        rung = false;
        return;
    }
    if (!rung && now - since <= STALL_MS) return;
    if (!rung || !multicore_doorbell_is_set_other_core((uint)bell)) {
        if (rung && now - rung_at < RING_MS) return;
        rung = true;                      /* (again: it landed in a handler) */
        rung_at = now;
        multicore_doorbell_set_other_core((uint)bell);
    } else if (now - rung_at > 1000) {    /* never taken */
        log_str("\n*** core 0 stuck with interrupts off\n*** restarting\n");
        restart();
    }
}

void diag_init(void)
{
    if (ring.magic != LOG_MAGIC || ring.head >= LOG_SIZE || ring.len > LOG_SIZE) {
        memset(&ring, 0, sizeof ring);
        ring.magic = LOG_MAGIC;
    }
    ring.boots++;
    log_str("\n--- start ");
    log_dec(ring.boots);
    log_str(watchdog_caused_reboot() ? " (watchdog restart) ---\n" : " ---\n");
    stdio_set_driver_enabled(&log_driver, true);

    bell = multicore_doorbell_claim_unused(1u << 0, false);   /* rings on core 0 */
    if (bell < 0) return;
    uint irq = multicore_doorbell_irq_num((uint)bell);
    irq_set_exclusive_handler(irq, bell_isr);
    irq_set_priority(irq, 0);                              /* above every other */
    irq_set_enabled(irq, true);
}
