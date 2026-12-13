#include "hal.h"

/* Panel MCU link on UART1 (docs/hardware.md "Panel MCU"), set up as the original firmware does: PSC1 module 12,
 * PINMUX4 nibbles 6 and 7 = UART1 RXD/TXD, MDR = 0 (16x), DLL = 25, DLH = 0 (186 MHz / 16 / 25 = 465,000),
 * LCR = 3 (8N1), FCR = 7 then 1 (FIFOs reset, trigger 1; Enaga writes 0x81, trigger 8), then the two enables
 * PWREMU_MGMT = 0x2001 and 0x6001. The MCU sends all 16 analogue channels continuously, about 4,200 messages
 * (12,600 bytes) a second whether or not a pad is touched (smpltrek-re session M1, measured), so the 16-byte FIFO fills in about 1.3 ms.
 * Start-up polls; from uart1_irq_start on, the receive interrupt (IER = 1) moves the bytes into a ring that
 * uart1_poll parses in the main loop. The original firmware also takes receive interrupts, at trigger level 1:
 * an interrupt a byte, each one also waking the main loop for a full pass. At trigger 8, bytes left under the
 * level raise the character time-out interrupt four character times (86 us) after the last one (SPRUH79C
 * 30.2.5.3.1), and the MCU's 3-byte messages come about 240 us apart, so it is one interrupt a message instead of
 * one a byte: on the emulator, 4,194 a second against 12,582, and main-loop passes 4,888 against 12,766. A
 * burst still has 8 bytes of FIFO before an overrun.
 *
 * From uart1_irq_start on, the bytes come by EDMA instead (the review's E3, step 2): UART1's receive event (EDMA3_0
 * event 12, raised with FCR's DMAMODE1 set when the FIFO's level reaches the trigger, here 1) moves each byte into
 * dma_ring, 8 KiB (650 ms of the MCU's traffic), through PaRAM set 12 relinked from set 68 at the end, so it goes
 * round for ever. No UART interrupt is taken; uart1_poll, each main-loop pass (at least every audio block), takes
 * what the channel's destination address has passed, after invalidating the cache over it (the EDMA writes behind
 * the cache). So the panel's 4,200 messages a second wake the CPU not at all. A main loop held up for more than the
 * ring's 650 ms loses the oldest bytes unseen (the parser resynchronises at the next status byte). If bytes wait in
 * the FIFO while the ring doesn't move for 5 ms (the event never came: not seen on the emulator, untried on a unit),
 * it goes back to the interrupt at trigger 8 and says so in uart1_dma_failed, which the kernel logs.
 *
 * Arrival times: a message's time is when its bytes came, not when uart1_poll got to them, which a busy main loop
 * (the card, a slow draw) can put tens of milliseconds later. With the EDMA, the audio interrupt calls uart1_mark
 * once a block: how many bytes the channel had written by then, and the time. A byte's time is that of the first
 * mark that counted it: up to a block (1.33 ms) after it came. The marks cover 680 ms, more than dma_ring; a byte
 * older than every mark gets the oldest mark's time, and one no mark has counted yet the time now. Through the
 * interrupt (or polling, before it), a byte's time is when it was drained from the FIFO. */
#define UART_RBR  0x00
#define UART_THR  0x00
#define UART_IER  0x04
#define UART_FCR  0x08
#define UART_LCR  0x0C
#define UART_MCR  0x10
#define UART_LSR  0x14
#define UART_DLL  0x20
#define UART_DLH  0x24
#define UART_PWREMU 0x30
#define UART_MDR  0x34
#define LSR_DR    0x01
#define LSR_OE    0x02
#define LSR_THRE  0x20
#define LSR_TEMT  0x40
#define MCR_LOOP  0x10

u16 pad_value[16];
u8 mcu_info[6];
u32 pad_messages, mcu_replies, uart1_dropped;
u32 uart1_rx_bytes;                      /* every byte the receiver delivered, message or not */
u32 uart1_overruns;                      /* LSR OE seen: bytes lost in the receive FIFO */
u32 uart1_ring_lost;                     /* bytes dropped because the ring was full */
u8 uart1_rx_last;
int uart1_dma_failed;                    /* 1: the EDMA reception never moved, so the receive interrupt took over */
int uart1_loopback_ok;                   /* the receiver self-test at set-up: a byte sent in internal loopback came back */
void (*pad_callback)(int channel, unsigned value, u32 ms);
static int loopback_test(void);

void uart1_init(void)
{
    psc_enable(PSC1, PSC1_UART1);
    pinmux_set(4, 6, 2);
    pinmux_set(4, 7, 2);
    REG32(UART1 + UART_MDR) = 0;
    REG32(UART1 + UART_DLL) = 25;
    REG32(UART1 + UART_DLH) = 0;
    REG32(UART1 + UART_LCR) = 3;
    REG32(UART1 + UART_FCR) = 7;
    REG32(UART1 + UART_FCR) = 0x81;            /* FIFO on, receive trigger 8 bytes (bits 7-6 = 2); the original: 1 */
    REG32(UART1 + UART_IER) = 0;
    REG32(UART1 + UART_PWREMU) = 0x2001;
    REG32(UART1 + UART_PWREMU) = 0x6001;
    uart1_loopback_ok = loopback_test();
}

/* Receiver self-test at set-up, for diagnosing a link that sends but never receives. MCR LOOP
 * feeds the transmitter's output into the receiver inside the UART and holds the TXD pin high (SPRUH79 "Loopback
 * control"), so the MCU sees nothing. A byte that comes back proves the receive side of the peripheral (reset
 * release, FIFO, LSR DR, RBR); one that does not points at this set-up. Then back to normal with the FIFO empty. */
static int loopback_test(void)
{
    u32 start = tsc_read();
    u8 got = 0;
    int ok = 0;
    REG32(UART1 + UART_MCR) = MCR_LOOP;
    REG32(UART1 + UART_THR) = 0x5A;
    while (!(REG32(UART1 + UART_LSR) & LSR_DR))
        if (tsc_read() - start > 10 * TICKS_PER_MS) goto out;
    got = (u8)REG32(UART1 + UART_RBR);
    ok = got == 0x5A;
out:
    start = tsc_read();
    while (!(REG32(UART1 + UART_LSR) & LSR_TEMT))              /* the shift register empty before the pin is reconnected */
        if (tsc_read() - start > 10 * TICKS_PER_MS) break;
    REG32(UART1 + UART_MCR) = 0;
    return ok;
}

void uart1_send(u8 byte)
{
    u32 start = tsc_read();
    while (!(REG32(UART1 + UART_LSR) & LSR_THRE))
        if (tsc_read() - start > 10 * TICKS_PER_MS) { uart1_dropped++; return; }   /* transmitter never ready: drop the byte */
    REG32(UART1 + UART_THR) = byte;
}

/* Messages from the MCU: `Bn lo hi` = analogue channel n, 14-bit lo | hi << 7 (channels 0-14 pads,
 * 15 battery); `A1` + six bytes = MCU information (bytes 3-5 shown as the MCU version). */
static u8 msg[8];
static unsigned msg_len, msg_need;
static u32 msg_ms;                              /* the arrival time of the message's last byte so far */

#define RING 1024u                              /* bytes: about 80 ms of the MCU's traffic */
static u8 ring[RING];
static u32 ring_ms[RING];                       /* each byte's arrival time, ms */
static volatile u32 ring_head, ring_tail;      /* head: written by the receiver; tail: by uart1_poll */
static int irq_on;

#define DMA_RING     8192u                     /* bytes, a power of two */
#define DMA_EVENT    12u                       /* UART1 receive (SPRS590 table 6-12): channel and PaRAM set 12 */
#define DMA_RELOAD   68u                       /* its copy for the relink (audio has 0, 1 and 64-67) */
#define PARAM(n)     (EDMA + 0x4000 + 0x20 * (n))
#define EDMA_EMCR    (EDMA + 0x0308)
#define EDMA_DRAE1   (EDMA + 0x0348)
#define EDMA_S1_EECR (EDMA + 0x2228)
#define EDMA_S1_EESR (EDMA + 0x2230)
#define EDMA_S1_SECR (EDMA + 0x2240)
static u8 dma_ring[DMA_RING] __attribute__((aligned(128)));
static u32 dma_tail;                           /* the next byte of dma_ring to take */
static int dma_on;
static u32 dma_stuck_since;                    /* wall_cycles when bytes were first seen waiting, the ring still; 0: not */

#define MARKS 512u                              /* 512 audio blocks, 680 ms */
static volatile u32 mark_bytes[MARKS], mark_ms[MARKS];   /* bytes the channel had written in all, and when */
static volatile u32 mark_head;                 /* marks made; written by the audio interrupt only */
static volatile u32 mark_offset, mark_total;   /* the audio interrupt's: the last destination offset, bytes in all */
static u32 mark_tail;                          /* uart1_poll's: the first mark that may not have counted taken_total */
static u32 taken_total;                        /* bytes taken from dma_ring in all */

static void drain(void)                        /* the FIFO into the ring */
{
    u32 lsr;
    while ((lsr = REG32(UART1 + UART_LSR)) & LSR_DR) {
        u8 b = (u8)REG32(UART1 + UART_RBR);
        if (lsr & LSR_OE) uart1_overruns++;
        if (ring_head - ring_tail < RING) { ring_ms[ring_head % RING] = timer_ms(); ring[ring_head++ % RING] = b; }
        else uart1_ring_lost++;
    }
    if (lsr & LSR_OE) uart1_overruns++;
}

void uart1_isr(void) { drain(); }

static void irq_mode(void)                     /* reception by the receive interrupt, at trigger 8 */
{
    drain();
    REG32(UART1 + UART_IER) = 1;               /* received data available */
    irq_on = 1;
}

static void rx_param(u32 n)                    /* a byte an event from RBR into the ring, round and round */
{
    REG32(PARAM(n) + 0x00) = 0;                /* OPT: A-synchronised, increments, no completion interrupt */
    REG32(PARAM(n) + 0x04) = UART1 + UART_RBR;
    REG32(PARAM(n) + 0x08) = DMA_RING << 16 | 1;            /* BCNT bytes, ACNT 1 */
    REG32(PARAM(n) + 0x0C) = (u32)dma_ring;
    REG32(PARAM(n) + 0x10) = 1u << 16;         /* SRCBIDX 0 (RBR each time), DSTBIDX 1 */
    REG32(PARAM(n) + 0x14) = DMA_RING << 16 | (0x4000u + 0x20u * DMA_RELOAD);   /* LINK: the reload copy */
    REG32(PARAM(n) + 0x18) = 0;
    REG32(PARAM(n) + 0x1C) = 1;                /* CCNT 1 */
}

void uart1_irq_start(void)                     /* call with interrupts off; the caller enables the CPU interrupt */
{
    cache_wbinv(dma_ring, DMA_RING);           /* no dirty line of it (BSS zeroed by the CPU) may land on the EDMA's bytes */
    rx_param(DMA_EVENT);
    rx_param(DMA_RELOAD);
    REG32(UART1 + UART_IER) = 0;
    REG32(EDMA_DRAE1) |= 1u << DMA_EVENT;      /* the channel in the DSP's shadow region, as audio's */
    REG32(EDMA_S1_SECR) = 1u << DMA_EVENT;
    REG32(EDMA_EMCR) = 1u << DMA_EVENT;
    REG32(EDMA_S1_EESR) = 1u << DMA_EVENT;
    dma_tail = 0;
    dma_stuck_since = 0;
    mark_offset = mark_total = taken_total = 0;
    mark_tail = mark_head;
    dma_on = 1;
    drain();                                   /* the FIFO empty, then DMA mode at once (a byte takes 21.5 us), so the */
    REG32(UART1 + UART_FCR) = 0x09;            /* first level rise is the event's: FIFO on, DMAMODE1, trigger 1 */
    uart1_overruns = 0;                        /* the FIFO overflows while start-up mounts the card (unit session 17:
                                                  1 at every boot): those bytes were lost before anyone listened */
}

void uart1_mark(void)                          /* the audio interrupt, once a block */
{
    u32 offset, n;
    if (!dma_on) return;
    offset = (REG32(PARAM(DMA_EVENT) + 0x0C) - (u32)dma_ring) % DMA_RING;
    mark_total += (offset - mark_offset) % DMA_RING;   /* DMA_RING a power of two: right across the wrap */
    mark_offset = offset;
    n = mark_head % MARKS;
    mark_bytes[n] = mark_total;
    mark_ms[n] = timer_ms();
    mark_head++;                               /* last: uart1_poll reads a mark only below mark_head */
}

static u32 arrival_ms(void)                    /* of the byte taken_total counts next */
{
    u32 head = mark_head;
    if (head - mark_tail > MARKS - 1) mark_tail = head - (MARKS - 1);   /* the older ones are overwritten */
    /* past every mark with mark_bytes <= taken_total (unsigned, so it holds across the wrap) */
    while (mark_tail != head && mark_bytes[mark_tail % MARKS] - taken_total - 1 >= 0x80000000u) mark_tail++;
    return mark_tail != head ? mark_ms[mark_tail % MARKS] : timer_ms();
}

static void dma_take(u32 from, u32 to)         /* dma_ring[from, to) into the ring */
{
    cache_inv(dma_ring + from, to - from);
    for (; from < to; from++, taken_total++) {
        if (ring_head - ring_tail < RING) { ring_ms[ring_head % RING] = arrival_ms(); ring[ring_head++ % RING] = dma_ring[from]; }
        else uart1_ring_lost++;
    }
}

static void dma_poll(void)
{
    u32 head, marks, total, offset, written, lsr;
    do {                                       /* the channel's offset and the last mark's, with no mark between */
        marks = mark_head;
        total = mark_total;
        offset = mark_offset;
        head = (REG32(PARAM(DMA_EVENT) + 0x0C) - (u32)dma_ring) % DMA_RING;
    } while (marks != mark_head);
    if (dma_on) {
        /* Bytes the channel has written in all, less those waiting: the count of the first waiting byte. If the main
         * loop was away longer than the ring lasts (680 ms of panel readings), the channel wrote over bytes nobody
         * read, and taken_total would stay that far behind: every later byte would take the time of a mark a ring
         * earlier (unit session 29: 682 ms from then on). */
        written = total + (head - offset) % DMA_RING - (head - dma_tail) % DMA_RING;
        if (written - taken_total - 1 < 0x80000000u) { uart1_ring_lost += written - taken_total; taken_total = written; }
    }
    if (head != dma_tail) {
        if (head < dma_tail) {                 /* round the end */
            dma_take(dma_tail, DMA_RING);
            dma_tail = 0;
        }
        dma_take(dma_tail, head);
        dma_tail = head;
        dma_stuck_since = 0;
        return;
    }
    lsr = REG32(UART1 + UART_LSR);
    if (lsr & LSR_OE) uart1_overruns++;
    if (!(lsr & LSR_DR)) { dma_stuck_since = 0; return; }
    if (!dma_stuck_since) { dma_stuck_since = wall_cycles() | 1; return; }   /* wall time: the CPU sleeps meanwhile */
    if (wall_cycles() - dma_stuck_since < 5 * TICKS_PER_MS) return;
    REG32(EDMA_S1_EECR) = 1u << DMA_EVENT;     /* the event never came: the interrupt instead */
    dma_on = 0;
    uart1_dma_failed = 1;
    REG32(UART1 + UART_FCR) = 0x81;
    irq_mode();
}

int uart1_poll(void)
{
    int completed = 0;
    if (dma_on) dma_poll();
    else if (!irq_on) drain();
    while (ring_tail != ring_head) {
        u8 b = ring[ring_tail % RING];
        msg_ms = ring_ms[ring_tail % RING];
        ring_tail++;
        uart1_rx_bytes++;
        uart1_rx_last = b;
        if (msg_need == 0) {
            if ((b & 0xF0) == 0xB0) { msg[0] = b; msg_len = 1; msg_need = 3; }
            else if (b == 0xA1) { msg[0] = b; msg_len = 1; msg_need = 7; }
            continue;                           /* anything else: not a message start, dropped */
        }
        if (b & 0x80) {                         /* a new status byte inside a message: resynchronise */
            msg_need = 0;
            if ((b & 0xF0) == 0xB0) { msg[0] = b; msg_len = 1; msg_need = 3; }
            else if (b == 0xA1) { msg[0] = b; msg_len = 1; msg_need = 7; }
            continue;
        }
        msg[msg_len++] = b;
        if (msg_len == msg_need) {
            if (msg[0] == 0xA1) {
                for (int i = 0; i < 6; i++) mcu_info[i] = msg[1 + i];
                mcu_replies++;
            } else {
                pad_value[msg[0] & 0x0F] = (u16)(msg[1] | (msg[2] << 7));
                pad_messages++;
                if (pad_callback) pad_callback(msg[0] & 0x0F, pad_value[msg[0] & 0x0F], msg_ms);
            }
            msg_need = 0;
            completed = 1;
        }
    }
    return completed;
}

/* `C1 a b c v`: LED (a, b, c) to v. */
void led_set(u8 a, u8 b, u8 c, u8 value)
{
    uart1_send(0xC1);
    uart1_send(a);
    uart1_send(b);
    uart1_send(c);
    uart1_send(value);
}
