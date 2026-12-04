#include "hal.h"

/* Two clocks. The CPU's cycle counter (tsc_read, 372 MHz) times waits and measures loads. It stops while the
 * megamodule is powered down at IDLE (SPRUFE8B 2.9.14.3; sleep_setup), so time that spans a sleep comes from
 * wall_cycles. Until sleep_setup that is the cycle counter itself; from then on it is TIMER64P0's count, which goes on
 * while the core sleeps (the tick below is what wakes it). Each period is TIMER_COUNTS counts (PRD12 + 1,
 * SPRUH79C ch. 29), so a count that went down since the last reading has passed the period once; wall_cycles must therefore be
 * read at least once a period, and the tick does (watchdog_isr). A section with interrupts off for over 10 ms
 * loses whole periods. The count is scaled to CPU cycles (16.16) and accumulated, so the u32 wraps as the cycle
 * counter's would.
 *
 * TIMER64P0's input is believed to be the 24 MHz oscillator (PLL0_AUXCLK). timer_init measures it against the cycle
 * counter over 10 ms (wall_khz, logged as "CLOCK 24000 KHZ"), so a wrong belief can't skew time, only the tick's
 * length. If it doesn't count, wall_cycles stays the cycle counter and sleep_setup leaves the megamodule on.
 *
 * TIMER64P0 runs continuously (TCR: PWID12 = 1, ENAMODE12 = continuous; PRD12 = TIMER_PERIOD) and raises event 4
 * (TINT12) at each period, the original firmware's clock tick: the kernel's watchdog interrupt (kernel/watchdog.c).
 * timer64_counts() reports whether it advances. */

static u32 last_ticks, ms_count, ms_remainder;
static u32 wall_last, wall_last_tsc, wall_scale;   /* TIM12 and the cycle counter at the last reading; CPU cycles a
                                                       count, 16.16 */
static u64 wall_acc;                         /* CPU cycles, 16.16 */
static int wall_on;                          /* from sleep_setup: time from TIM12 */
u32 wall_khz;

u32  irq_global_disable(void);                /* start.s */
void irq_global_enable(void);

static u32 counts_since(u32 now, u32 last)   /* TIM12 counts from last to now, across at most one period */
{
    return now >= last ? now - last : now + TIMER_COUNTS - last;
}

static void wall_init(void)
{
    u32 now, last = REG32(TIMER0 + 0x10), start = tsc_read(), cycles, counts = 0;
    do {                                     /* read far more often than once a period, at any believable input */
        now = REG32(TIMER0 + 0x10);
        cycles = tsc_read() - start;
        counts += counts_since(now, last);
        last = now;
    } while (cycles < 10u * TICKS_PER_MS);
    /* kHz = counts / ms, the ms from the cycle counter; rounded to the nearest kHz. 1 MHz to 186 MHz is believable */
    wall_khz = (u32)(((u64)counts * TICKS_PER_MS + cycles / 2) / cycles);
    if (wall_khz < 1000u || wall_khz > 186000u) wall_khz = 0;
    else wall_scale = (u32)(((u64)TICKS_PER_MS << 16) / wall_khz);
    wall_last = REG32(TIMER0 + 0x10);
    wall_last_tsc = tsc_read();
    wall_acc = (u64)wall_last_tsc << 16;   /* starts where the cycle counter is */
}

u32 wall_cycles(void)                       /* any context */
{
    u32 gie, tim, tsc, result;
    if (!wall_khz) return tsc_read();
    gie = irq_global_disable();
    tim = REG32(TIMER0 + 0x10);
    tsc = tsc_read();
    if (wall_on) wall_acc += (u64)counts_since(tim, wall_last) * wall_scale;
    else wall_acc += (u64)(tsc - wall_last_tsc) << 16;
    wall_last = tim;
    wall_last_tsc = tsc;
    result = (u32)(wall_acc >> 16);
    if (gie) irq_global_enable();
    return result;
}

void sleep_setup(void)                      /* after the tick's interrupt is on (watchdog_start) */
{
    u32 gie;
    if (!wall_khz) return;
    gie = irq_global_disable();
    wall_cycles();                           /* up to date from the cycle counter, then from TIM12 */
    wall_on = 1;
    REG32(PDCCMD) = 0x0001FFFFu;             /* MEGPD: IDLE powers the megamodule down until an interrupt */
    if (gie) irq_global_enable();
}

void timer_init(void)
{
    REG32(TIMER0 + 0x20) = 0;              /* TCR: stopped */
    REG32(TIMER0 + 0x18) = TIMER_PERIOD;   /* PRD12 */
    REG32(TIMER0 + 0x10) = 0;              /* TIM12 */
    REG32(TIMER0 + 0x04) = 0;              /* EMUMGT */
    REG32(TIMER0 + 0x08) = 0;              /* GPINTGPEN */
    REG32(TIMER0 + 0x0C) = 0;              /* GPDATGPDIR */
    REG32(TIMER0 + 0x24) = 5;              /* TGCR: TIM12 out of reset, dual 32-bit unchained */
    REG32(TIMER0 + 0x20) = 0x90;           /* TCR: continuous, PWID12 = 1 */
    wall_on = 0;
    wall_init();
    last_ticks = wall_cycles();
    ms_count = 0;
    ms_remainder = 0;
}

int timer64_counts(void)
{
    u32 before = REG32(TIMER0 + 0x10);
    delay_us(1000);
    return REG32(TIMER0 + 0x10) != before;
}

u32 timer_ticks(void) { return tsc_read(); }

u32 timer_ms(void)                          /* both contexts call it (USB MIDI from the audio interrupt, an app's ms()) */
{
    u32 gie = irq_global_disable(), result;
    u32 now = wall_cycles();
    ms_remainder += now - last_ticks;      /* wraps correctly in unsigned arithmetic */
    last_ticks = now;
    ms_count += ms_remainder / TICKS_PER_MS;   /* a constant divisor: GCC multiplies, no libgcc routine (0.2.9: the
                                                  subtraction loop it replaces cost a few cycles per elapsed ms) */
    ms_remainder %= TICKS_PER_MS;
    result = ms_count;
    if (gie) irq_global_enable();
    return result;
}

void delay_us(u32 us)
{
    u32 start = tsc_read();
    while (tsc_read() - start < us * 372u)
        ;
}

/* TIMER64P2 for the kernel's backstop (kernel/watchdog.c): its 12 half in dual 32-bit unchained mode, counting to
 * its period, where it raises event 25 (T64P2_TINTALL). The 10 ms tick restarts the count (backstop_timer_restart),
 * so the event only comes once the tick has stopped for a whole period. Its input is believed to be PLL0 SYSCLK2
 * (186 MHz, the ASYNC3 domain's default); a wrong belief only changes how long a hang takes to be seen. It has no PSC
 * module. */
#define T2_INPUT_KHZ 186000u

void backstop_timer_start(u32 ms)
{
    REG32(TIMER2 + 0x20) = 0;              /* TCR: stopped */
    REG32(TIMER2 + 0x24) = 0;              /* TGCR: both halves in reset */
    REG32(TIMER2 + 0x18) = ms * T2_INPUT_KHZ;   /* PRD12 */
    REG32(TIMER2 + 0x10) = 0;              /* TIM12 */
    REG32(TIMER2 + 0x24) = 5;              /* TGCR: TIM12 out of reset, dual 32-bit unchained */
    REG32(TIMER2 + 0x20) = 0x80;           /* TCR: ENAMODE12 continuous */
}

void backstop_timer_restart(void)          /* any context */
{
    REG32(TIMER2 + 0x20) = 0;              /* TCR: stopped, so TIM12 takes the write */
    REG32(TIMER2 + 0x10) = 0;
    REG32(TIMER2 + 0x20) = 0x80;
}

void backstop_timer_stop(void)
{
    REG32(TIMER2 + 0x20) = 0;
}
