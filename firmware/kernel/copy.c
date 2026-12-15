#include "kernel.h"
#include "string.h"

/* Background copies for apps (abi.h copy_start, copy_done; docs/design.md "Background copies"): memory to memory by
 * EDMA3 CC0's channel 30 on queue 1, which goes to transfer controller TC1. Everything else Enaga moves by EDMA (the
 * audio, the panel's bytes, the card, the screen) is on queue 0 and TC0, so a long transfer here never waits ahead
 * of theirs in a queue: a 4 KiB transfer on TC0 made the McASP underrun and stop (unit sessions 28 and 29). Channel 30
 * is UART2's receive event, which Enaga never enables: it is started by hand (ESR) and its completion read in IPR,
 * through the global registers; no interrupt is involved.
 *
 * TC1's priority on the system bus: at reset it is 0, the highest, as TC0's, and above the DSP's (2). Copies then
 * starved TC0's reads for the audio (the McASP underran, unit sessions 30 and 31) and slowed the DSP's own DDR work
 * about twentyfold. MSTPRI1 puts TC1 at 4, below both: in unit session 32 that ended the underruns and left the DSP
 * about 1.3 times slower beside a copy, for 1.5 to 2.5 % on the copies (7 measured the same).
 *
 * The EDMA's part is one transfer of whole 16 KiB rows of the destination, from its first 128-byte cache line
 * boundary; the CPU copies the rest in copy_start (under 128 bytes before it, under 16 KiB after). So the EDMA writes
 * only whole cache lines that belong to the destination alone, and a single trigger covers it (no chaining, which
 * the emulator CI pins doesn't have). copy_start writes the source back and invalidates those lines; the app touches
 * neither until the copy is done.
 *
 * Copies wait in a queue of ENAGA_COPIES, in order. The next one starts from the audio interrupt (each block) or from
 * copy_done, whichever finds the one before it complete first. */

#define CHANNEL   30u
#define BIT       (1u << CHANNEL)
#define PARAM(n)  (EDMA + 0x4000 + 0x20 * (n))
#define DMAQNUM3  (EDMA + 0x024C)            /* channels 24-31: 3 bits each, at 4 x (channel - 24) */
#define MSTPRI1   (SYSCFG0 + 0x114u)         /* EDMA3_0 TC1's priority: bits 12-14 */
#define TC1_PRIORITY 4u
#define EMCR      (EDMA + 0x0308)
#define ESR       (EDMA + 0x1010)
#define SECR      (EDMA + 0x1040)
#define IPR       (EDMA + 0x1068)
#define ICR       (EDMA + 0x1070)
#define OPT_AB    (1u << 2)                  /* AB-synchronised: a trigger moves ACNT x BCNT */
#define OPT_TCC   (CHANNEL << 12)
#define OPT_TCINTEN (1u << 20)               /* IPR bit 30 at the end */
#define LINE      128u                       /* L2's cache line */
#define ROW       16384u                     /* rows: the index fields are signed 16 bits */
#define SETTLE_MS 200u                       /* release: the longest wait for a copy in flight (about 45 MiB) */

typedef struct { u32 src, dst, rows; } copy_t;    /* the part for the EDMA: rows of ROW bytes */

static copy_t copy_queue[ENAGA_COPIES];       /* the copies waiting, oldest at copy_head */
static volatile u32 copy_head, copy_count;
static volatile u32 copy_issued, copy_finished;   /* copies started and copies complete, counted from boot: copy n is
                                               * the (n+1)th, by its low 31 bits; finished + count == issued */
static volatile int copy_in_flight;           /* copy_queue[copy_head] is on the EDMA */
static int copy_ready;                        /* TC1 is on and channel 30 is on queue 1 */

static int setup(void)
{
    if (copy_ready) return 0;
    if (psc_enable(PSC0, PSC0_EDMA_TC1) < 0) return -1;
    REG32(MSTPRI1) = (REG32(MSTPRI1) & ~(7u << 12)) | TC1_PRIORITY << 12;
    REG32(DMAQNUM3) = (REG32(DMAQNUM3) & ~(7u << 4 * (CHANNEL - 24))) | 1u << 4 * (CHANNEL - 24);
    REG32(EMCR) = BIT;
    REG32(SECR) = BIT;
    REG32(ICR) = BIT;
    copy_ready = 1;
    return 0;
}

static void launch(const copy_t *c)           /* interrupts off */
{
    REG32(PARAM(CHANNEL) + 0x00) = OPT_TCINTEN | OPT_TCC | OPT_AB;
    REG32(PARAM(CHANNEL) + 0x04) = c->src;
    REG32(PARAM(CHANNEL) + 0x08) = c->rows << 16 | ROW;   /* BCNT | ACNT */
    REG32(PARAM(CHANNEL) + 0x0C) = c->dst;
    REG32(PARAM(CHANNEL) + 0x10) = ROW << 16 | ROW;       /* DSTBIDX | SRCBIDX */
    REG32(PARAM(CHANNEL) + 0x14) = 0xFFFF;                /* BCNTRLD 0 (CCNT 1), no link */
    REG32(PARAM(CHANNEL) + 0x18) = 0;
    REG32(PARAM(CHANNEL) + 0x1C) = 1;                     /* CCNT */
    REG32(ICR) = BIT;
    REG32(ESR) = BIT;
    copy_in_flight = 1;
}

static void advance(void)                     /* interrupts off: retire a finished copy, start the next */
{
    for (;;) {
        if (copy_in_flight) {
            if (!(REG32(IPR) & BIT)) return;
            REG32(ICR) = BIT;
            copy_in_flight = 0;
            copy_head = (copy_head + 1) % ENAGA_COPIES;
            copy_count--;
            copy_finished++;
        }
        if (!copy_count) return;
        if (copy_queue[copy_head].rows) { launch(&copy_queue[copy_head]); return; }
        copy_head = (copy_head + 1) % ENAGA_COPIES;   /* nothing for the EDMA: done by the CPU in copy_start */
        copy_count--;
        copy_finished++;
    }
}

void copy_tick(void)                          /* audio interrupt, each block */
{
    if (copy_count) advance();
}

static int in_app(u32 at, u32 bytes) { return at >= ENAGA_APP_BASE && at <= ENAGA_APP_LIMIT && bytes <= ENAGA_APP_LIMIT - at; }

int32_t copy_start(void *dst, const void *src, uint32_t bytes)
{
    u32 d = (u32)dst, s = (u32)src, d0, d1, gie, number;
    copy_t c = {0, 0, 0};
    if (audio_in_callback || irq_active || !in_app(d, bytes) || !in_app(s, bytes)) return -1;
    if (bytes && d < s + bytes && s < d + bytes) return -1;
    if (copy_count == ENAGA_COPIES) return -2;
    if (setup() < 0) return -1;
    d0 = (d + LINE - 1) & ~(LINE - 1);
    if (d0 - d < bytes && (d + bytes - d0) / ROW) {   /* rows from the first line: the EDMA's; the ends: the CPU's, now */
        c.rows = (d + bytes - d0) / ROW;
        d1 = d0 + c.rows * ROW;
        memcpy(dst, src, d0 - d);
        memcpy((void *)d1, (const void *)(s + (d1 - d)), d + bytes - d1);
        c.src = s + (d0 - d);
        c.dst = d0;
        cache_wbinv((void *)c.src, d1 - d0);
        cache_inv((void *)c.dst, d1 - d0);
    } else {
        memcpy(dst, src, bytes);
    }
    gie = irq_global_disable();
    copy_queue[(copy_head + copy_count) % ENAGA_COPIES] = c;
    copy_count++;
    number = copy_issued++ & 0x7FFFFFFFu;
    advance();
    if (gie) irq_global_enable();
    return (int32_t)number;
}

int32_t copy_done(int32_t copy)
{
    u32 gie = irq_global_disable(), done;
    if (copy_count) advance();
    done = copy >= 0 && ((copy_finished - 1u - (u32)copy) & 0x7FFFFFFFu) < 0x40000000u;
    if (gie) irq_global_enable();
    return done;
}

void copy_forget(void)                        /* any context: the app is gone; what waits is dropped */
{
    u32 gie = irq_global_disable();
    copy_finished += copy_count - (u32)copy_in_flight;
    copy_count = (u32)copy_in_flight;
    if (gie) irq_global_enable();
}

void copy_settle(void)                        /* main context: before the app's memory is reused */
{
    u32 start = tsc_read(), gie;
    copy_forget();
    while (copy_in_flight && tsc_read() - start < SETTLE_MS * TICKS_PER_MS) {
        gie = irq_global_disable();
        advance();
        if (gie) irq_global_enable();
    }
    if (copy_in_flight) {                     /* never seen: the transfer is left to end on its own */
        copy_in_flight = 0;
        copy_count = 0;
        copy_finished = copy_issued;
        log_line("COPY STUCK");
    }
}
