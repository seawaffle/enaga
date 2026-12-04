#include "kernel.h"

/* A PC sampler for profiling on the unit (the debug port's PROFILE, tools/usb_debug.py profile): TIMER64P3 interrupts
 * every `interval` microseconds (its 12 half, dual 32-bit unchained, continuous; event 86 T64P3_TINTALL on CPU
 * interrupt 5) and the handler records the interrupted address (IRP) until the buffer is full. The emulator models
 * TIMER64P3 as it does TIMER64P2, and nothing else uses it. Its input is believed to be PLL0 SYSCLK2 (186 MHz), as
 * TIMER64P2's (timer.c); a wrong belief changes only the interval.
 *
 * What a sample means: the interrupt may nest in the app's audio callback (audio.c lets it in with the others), so the
 * app's audio code is sampled where it runs; while Enaga's own handlers run, interrupts are off, so their time shows
 * at the address the CPU returns to once they end (often the main loop's IDLE). An interval that is no multiple of
 * the audio block (1,333 us) keeps the samples from locking to one place in the block: the default is 1,013 us. */
#define TIMER3        0x01F0D000u
#define T3_INPUT_KHZ  186000u

u32 profile_samples[PROFILE_SAMPLES];
volatile u32 profile_count;                   /* samples taken since profile_start */
volatile int profile_running;
u32 profile_interval_us;

void profile_start(u32 interval_us)
{
    if (interval_us < PROFILE_MIN_US) interval_us = PROFILE_MIN_US;
    if (interval_us > PROFILE_MAX_US) interval_us = PROFILE_MAX_US;
    profile_stop();
    profile_interval_us = interval_us;
    profile_count = 0;
    REG32(TIMER3 + 0x24) = 0;                 /* TGCR: both halves in reset */
    REG32(TIMER3 + 0x18) = interval_us * (T3_INPUT_KHZ / 1000u) - 1u;   /* PRD12: it counts PRD12 + 1 a period */
    REG32(TIMER3 + 0x10) = 0;                 /* TIM12 */
    REG32(TIMER3 + 0x24) = 5;                 /* TGCR: TIM12 out of reset, dual 32-bit unchained */
    profile_running = 1;
    irq_enable(1u << IRQ_PROFILE);
    REG32(TIMER3 + 0x20) = 0x80;              /* TCR: ENAMODE12 continuous */
}

void profile_stop(void)                       /* any context */
{
    REG32(TIMER3 + 0x20) = 0;                 /* TCR: stopped */
    profile_running = 0;
}

void profile_isr(void)
{
    u32 n = profile_count;
    if (!profile_running) return;             /* an event raised before the stop */
    profile_samples[n] = irp_read();
    profile_count = ++n;
    if (n >= PROFILE_SAMPLES) profile_stop();
}
