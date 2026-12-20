#include "kernel.h"
#include "ff.h"

/* The card's own context (docs/design.md "The card off the main loop"). The file service's card work (files.c
 * files_card_round: a step of the neediest stream, then a step of the queue's head) runs on a stack of its own, so
 * that it can give way to the main loop in the middle of a FatFs call: when the SD driver waits on the card (the
 * transfer by EDMA, the card programming a write) and the round has had its slice, the hook switches back, and the
 * main loop goes on with input, update and draw; the next pass resumes the round where it stopped. So the card holds
 * the main loop for one slice a pass however slow it is, where a write the card took 300 ms over used to hold it
 * that long (unit session 35).
 *
 * Only files_service starts rounds, and only from the main loop. Anything else that uses the card first lets a round
 * in progress finish (card_quiesce, without giving way meanwhile): the file service's own calls, and every FatFs
 * call from elsewhere through FatFs's volume lock (ff_mutex_take below, FF_FS_REENTRANT). A round's callbacks to the
 * app are delivered by files_service once the round is back, in the main context, so the card context never runs
 * app code. Audio interrupts it as they do the main loop, on its stack (256 KiB, as the others).
 *
 * The switch is the worker's (worker_switch in start.s), at a call boundary. While the card context runs,
 * card_executing is set; an app dropped then (an exception or the watchdog, from code running on this stack for the
 * app) leaves the round abandoned with the stack (card_discard), and the file service resets and remounts, as it
 * did when the main context was abandoned in a FatFs call. */

#define FRAME_WORDS 16u                      /* worker_switch's frame: B3 in word 12, B14 in word 11 */

extern char _card_stack_bottom[], _card_stack_top[];
void worker_switch(u32 *save_sp, u32 sp);    /* start.s */

static u32 resumer_sp, card_sp;
static int started;                          /* card_sp holds a frame to switch to */
static int mid;                              /* a round started and not yet back at its end */
static int quiescing;                        /* card_quiesce: the hook does not give way */
static u32 slice_start, slice_ticks;
volatile int card_executing;                 /* on the card's stack now */
u32 card_pauses;                             /* times a round gave way in the middle (STATUS CARD_PAUSES) */
/* STATUS CARD_TIME, in CPU cycles: on the card's context (its rounds, audio's interrupts among them), and given way in
 * the middle of a round (from the pause to the resume). */
u64 card_run_ticks, card_paused_ticks;
static u32 paused_at;
/* Tests on the emulator, whose card answers at once, set this to give way at every wait (tests/test_card_context.py).
 * In .data, so a write before start-up is kept. */
__attribute__((section(".data"))) volatile u32 card_test_pause;

static void entry(void)                      /* the context's first frame returns here */
{
    for (;;) {
        files_card_round();
        mid = 0;
        worker_switch(&card_sp, resumer_sp);
    }
}

static void make_frame(void)
{
    u32 *frame = (u32 *)(((u32)_card_stack_top - 8) & ~7u) - FRAME_WORDS, b14, i;
    for (i = 0; i < FRAME_WORDS; i++) frame[i] = 0;
    __asm__ volatile("mv .s2 b14, %0" : "=b"(b14));
    frame[11] = b14;
    frame[12] = (u32)entry;
    card_sp = (u32)frame;
    started = 1;
}

/* Continue the round in progress, or start one, for up to `ticks` before the next wait on the card gives way.
 * 1: the round ended; 0: it gave way in the middle. Main context (or the worker's, through card_quiesce). */
int card_resume(u32 ticks)
{
    if (card_executing) return 1;
    if (!started) make_frame();
    slice_start = tsc_read();
    if (mid) card_paused_ticks += slice_start - paused_at;
    mid = 1;
    slice_ticks = ticks;
    card_executing = 1;
    worker_switch(&resumer_sp, card_sp);
    card_executing = 0;
    paused_at = tsc_read();
    card_run_ticks += paused_at - slice_start;
    return !mid;
}

int card_busy(void) { return mid; }          /* a round is in the middle of its work */

/* sd_wait_hook: the driver waits on the card. Feeds the watchdog; in the card context, past the slice and not
 * while the CPU itself is moving the data (EDMA off: the controller's FIFO would overflow), gives way. */
void card_wait(void)
{
    watchdog_feed_card();
    if (card_executing && !quiescing && !sd_cpu_moving && (card_test_pause || tsc_read() - slice_start >= slice_ticks)) {
        card_pauses++;
        worker_switch(&card_sp, resumer_sp);
    }
}

/* The round in progress, if any, to its end, at once. From anywhere but the card context and interrupts. */
void card_quiesce(void)
{
    if (card_executing || irq_active) return;
    quiescing = 1;
    while (mid) card_resume(0);
    quiescing = 0;
}

u32 card_discards;                           /* rounds abandoned so (tests/test_card_context.py) */

void card_discard(void)                      /* apps_drop while the card context ran: the round and its stack forgotten */
{
    card_discards++;
    started = mid = quiescing = 0;
    card_executing = 0;
}

/* FatFs's volume lock (FF_FS_REENTRANT): a FatFs call from outside the card context waits for the round. Never fails. */
int ff_mutex_create(int vol) { (void)vol; return 1; }
void ff_mutex_delete(int vol) { (void)vol; }
int ff_mutex_take(int vol) { (void)vol; card_quiesce(); return 1; }
void ff_mutex_give(int vol) { (void)vol; }
