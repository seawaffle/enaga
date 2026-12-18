#include "kernel.h"

/* The watchdog. TIMER64P0's period interrupt (every 10 ms, CPU interrupt 4: timer.c, irq.c) checks three things:
 *
 *   - the app's audio callback has not been running for WATCHDOG_AUDIO_MS. The callback runs with this
 *     interrupt allowed to nest (audio.c), so a callback that never returns is seen;
 *   - the main loop has called watchdog_feed within WATCHDOG_MAIN_MS;
 *   - an app's stop() has not run longer than APPS_STOP_MS (apps.c), fed or not.
 *
 * A hang while an app is loaded, starting or stopping is the app's: it is dropped as with fatal() and the
 * kernel loop continues. With no app it is Enaga's own: the kernel crash screen. Times come from the
 * time-stamp counter (32 bits, 11.5 s).
 *
 * Card work feeds the watchdog as it goes (watchdog_feed_card: the SD driver's waits, the file service's
 * chunks), since an immediate file call on a big file or a slow card may take longer than WATCHDOG_MAIN_MS. Inside
 * one call to the app (its start-up, stop, or a callback from the main loop) that holds for WATCHDOG_CARD_MS from
 * the call's start, no longer: an app that loops on card work in update is dropped within 1 s after that.
 *
 * Behind the tick, the backstop, for code that hangs with interrupts disabled (a kernel handler, or an app that
 * clears GIE), which stops the tick itself. TIMER64P2 counts to BACKSTOP_MS and its event goes to the CPU's exception
 * input, not to an interrupt (irq_exception_route); an external exception is taken whatever GIE says. Every tick
 * restarts the count (backstop_kicks counts them), so the event only comes once the tick has been stopped for
 * BACKSTOP_MS: never in normal running, and when it comes it is a hang, so it is never resumed (a design from
 * smpltrek-re's emulator work: resuming would depend on the chip taking the exception only where the code can be
 * resumed, NTSR.IB clear). It goes through the exception path (exception.c): an app's hang drops the app, and the
 * kernel loop goes on with interrupts on; Enaga's own is the crash screen. The crash screen and the switch-off, which wait with interrupts off on purpose,
 * stop it first (backstop_stop). It replaces the C6748's hardware watchdog (TIMER64P1 in watchdog mode): once
 * armed only a reset stops that, and Enaga must be able to hand the chip to the original firmware, which uses
 * TIMER64P1 itself. Not covered, as the hardware watchdog would: the CPU stalled on a bus access, a hang in the
 * exception handler (NMIE is off there), code that rewrites the interrupt controller or TIMER64P2. */
#define WATCHDOG_MAIN_MS  1000u
#define WATCHDOG_AUDIO_MS 100u
#define WATCHDOG_CARD_MS  5000u               /* about 38 MB read or 10 MB written at a unit's card speeds */
#define BACKSTOP_MS       500u                /* 50 ticks missed; under WATCHDOG_MAIN_MS */

volatile u32 watchdog_ticks;
volatile u32 backstop_kicks;                  /* restarts of the backstop's count by the tick */
int backstop_running;
u32 watchdog_irp;
int watchdog_tripped;
static volatile u32 fed;

void watchdog_feed(void) { fed = tsc_read(); }

void watchdog_feed_card(void)
{
    if ((app_calling || app_busy) && tsc_read() - app_call_start > WATCHDOG_CARD_MS * TICKS_PER_MS) return;
    watchdog_feed();
}

void watchdog_start(void)
{
    watchdog_feed();
    irq_enable(1u << IRQ_WATCHDOG);
    backstop_start();
}

void backstop_start(void)
{
    backstop_timer_start(BACKSTOP_MS);
    irq_exception_route(BACKSTOP_EVENT, 1);
    backstop_running = 1;
}

void backstop_stop(void)                      /* any context */
{
    irq_exception_route(BACKSTOP_EVENT, 0);
    backstop_timer_stop();
    irq_event_clear(BACKSTOP_EVENT);          /* an event raised while the timer stopped */
    backstop_running = 0;
}

static void dropped_at(const char *reason)   /* where the app was when the watchdog came, logged before the reason:
                                                * "AT <address>", the address to look up in the app's .elf */
{
    char text[12] = "AT ";
    u32 v = irp_read();
    int i;
    for (i = 0; i < 8; i++) text[3 + i] = "0123456789ABCDEF"[(v >> (28 - 4 * i)) & 15];
    text[11] = 0;
    log_line(text);
    apps_fatal(reason);
}

void watchdog_isr(void)
{
    u32 now = tsc_read();
    watchdog_ticks++;
    wall_cycles();                            /* read at least once a period, or the wall clock loses one (timer.c) */
    if (backstop_running) {
        backstop_timer_restart();
        backstop_kicks++;
    }
    if (audio_in_callback && now - audio_callback_start > WATCHDOG_AUDIO_MS * TICKS_PER_MS)
        dropped_at("APP HUNG IN AUDIO");
    audio_check();
    if (app_stopping && now - app_stop_start > APPS_STOP_MS * TICKS_PER_MS)
        dropped_at("APP STOP TOO LONG");
    if (now - fed > WATCHDOG_MAIN_MS * TICKS_PER_MS) {
        if (app_current || app_busy) dropped_at("APP NOT RESPONDING");
        watchdog_irp = irp_read();
        watchdog_tripped = 1;
        kernel_crash("WATCHDOG");
    }
}
