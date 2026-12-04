#include "kernel.h"

/* The app's background worker (abi.h worker_start, worker_yield, worker_running; docs/design.md "The background
 * worker"). One job at a time, on its own 256 KiB stack below the kernel's (link.ld). The kernel loop runs it where
 * a pass would otherwise sleep (main.c), for a slice of WORKER_SLICE_MS: the job calls worker_yield in its loops,
 * which comes straight back inside the slice and otherwise switches to the kernel loop until the next pass. So it
 * never runs during update, draw or an event, and needs no locks against them; audio interrupts it as they do the
 * main loop, on its stack. It runs as the app's code (app_calling), so a fault in it drops the app, and a job that
 * stops yielding stops the passes that feed the watchdog: APP NOT RESPONDING after 1 s.
 *
 * Paused while the menu is open, like update and draw. When the app stops, worker_wind_up runs before stop(): yield
 * then returns 0 and the job has WORKER_WIND_UP_MS to return (to close a file it was writing, say). After that, or
 * when the app is dropped, the job is abandoned with its stack. The switch is at a call boundary (worker_switch in
 * start.s): only what a callee must preserve moves. */

#define WORKER_SLICE_MS   1u
#define WORKER_WIND_UP_MS 500u
#define CANARY_WORDS      16u
#define CANARY            0x574B5354u        /* "TSKW" */
#define FRAME_WORDS       16u                /* worker_switch's frame: B3 in word 12, B14 in word 11 */

extern char _worker_stack_bottom[], _worker_stack_top[];
void worker_switch(u32 *save_sp, u32 sp);    /* start.s */

static u32 kernel_sp, worker_sp, slice_start;
static void (*job)(void *);
static void *job_user;
static volatile int active;                  /* a job started and not yet returned or abandoned */
static volatile int stopping;                /* worker_wind_up: yield returns 0 */
volatile int worker_executing;               /* on the worker's stack now (exception.c and the watchdog read it) */
u32 worker_slices;

static void entry(void)                      /* the job's first frame returns here (worker_start) */
{
    job(job_user);
    active = 0;
    for (;;) worker_switch(&worker_sp, kernel_sp);   /* never resumed: worker_slice sees !active */
}

int32_t worker_start(void (*fn)(void *), void *user)
{
    u32 *frame, *canary, b14, i;
    if (!fn || active || worker_executing || audio_in_callback || irq_active) return -1;
    canary = (u32 *)_worker_stack_bottom;
    for (i = 0; i < CANARY_WORDS; i++) canary[i] = CANARY;
    frame = (u32 *)(((u32)_worker_stack_top - 8) & ~7u) - FRAME_WORDS;
    for (i = 0; i < FRAME_WORDS; i++) frame[i] = 0;
    __asm__ volatile("mv .s2 b14, %0" : "=b"(b14));
    frame[11] = b14;
    frame[12] = (u32)entry;
    worker_sp = (u32)frame;
    job = fn;
    job_user = user;
    stopping = 0;
    active = 1;
    return 0;
}

int32_t worker_yield(void)
{
    if (!worker_executing) return 1;         /* from update, draw or an event: nothing to give way to */
    if (tsc_read() - slice_start >= WORKER_SLICE_MS * TICKS_PER_MS) {
        worker_switch(&worker_sp, kernel_sp);
    }
    return !stopping;
}

int32_t worker_running(void) { return active; }

void worker_slice(void)                      /* main context, kernel stack */
{
    u32 i, *canary = (u32 *)_worker_stack_bottom;
    int was;
    if (!active || worker_executing) return;
    was = app_calling;
    app_call_start = slice_start = tsc_read();
    app_calling = 1;
    worker_executing = 1;
    worker_slices++;
    worker_switch(&kernel_sp, worker_sp);
    worker_executing = 0;
    app_calling = was;
    for (i = 0; i < CANARY_WORDS; i++)
        if (canary[i] != CANARY) { active = 0; apps_fatal("APP WORKER STACK"); }
}

void worker_wind_up(void)                    /* apps_unload, before stop() */
{
    u32 start = tsc_read();
    if (!active) return;
    stopping = 1;
    while (active && tsc_read() - start < WORKER_WIND_UP_MS * TICKS_PER_MS) {
        watchdog_feed();
        worker_slice();
    }
    worker_discard();
}

void worker_discard(void)                    /* the job and its stack are forgotten */
{
    active = 0;
    stopping = 0;
    worker_executing = 0;
}
