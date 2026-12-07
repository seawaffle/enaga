#include "kernel.h"
#include "tusb.h"
#include "device/usbd_pvt.h"
#include "usb_c6748.h"
#include "usb_audio.h"

#include "portable/mentor/musb/musb_type.h"

/* USB audio (docs/design.md "E5 plan", step 4): 48 kHz, 16-bit, stereo each way, isochronous. At full speed USB
 * Audio Class 1.0, as the original firmware (smpltrek-re HW-18, HW-40), a packet every 1 ms frame; at high speed
 * (USB SPEED HIGH, docs/design.md "UAC2") USB Audio Class 2.0, a packet every 125 us microframe. The computer's audio
 * arrives as an input source (ENAGA_INPUT_USB: audio.c gives it to the app's callback in place of the jacks), and
 * what the app's callback puts out goes to the computer as well as to the jacks, before VOLUME, with no app code.
 *
 *   - Descriptors (usb.c): one AudioControl interface (0) whose header lists MIDI streaming (1), audio out (2) and
 *     audio in (3). Out: USB streaming terminal 1 -> line out terminal 2, endpoint 0x03, adaptive. In: line
 *     terminal 3 -> USB streaming terminal 4, endpoint 0x83, asynchronous. Both 196 bytes (49 frames at most).
 *     No feature unit, so computers use their own volume.
 *   - At high speed (usb.c) the audio is a function of its own, after MIDI's: a UAC2 AudioControl interface (2)
 *     with a clock source (1, the codec's crystal, 48 kHz fixed), USB streaming 2 -> line out 3, line 4 -> USB
 *     streaming 5 (stereo, "Main") and line 6 -> USB streaming 7 (18 channels, "Multitrack"), then audio out (3)
 *     and the two streams to the computer: stereo (4, endpoint 0x83, 28 bytes: 7 frames at most) and all 18
 *     channels (5, endpoint 0x84, 252 bytes; Main and Out 1-8), because Windows' shared mode takes at most eight
 *     channels and would otherwise get nothing. This
 *     driver takes the AudioControl interface too, and answers the clock's requests (UAC2 5.2.5.1): its frequency
 *     (CUR 48,000, RANGE the one rate; a SET is taken and another rate logged) and its validity (always valid).
 *   - This file is a TinyUSB class driver for the streaming interfaces: it claims them, allocates their FIFOs
 *     (double-buffered) and answers SET_INTERFACE. Alternate setting 1 starts a stream, 0 stops it. Computers also
 *     set and read each endpoint's sampling frequency as a stream starts (UAC1 5.2.3.2.3.1), although the
 *     descriptor offers no controls: SET_CUR is accepted (another rate than 48,000 is logged, as below) and the
 *     GETs answer 48,000. Any other request
 *     for these interfaces or endpoints is refused (a stall) and logged ("USB REQ 22 01 0200 0003": request type,
 *     request, value, index), so a computer's surprise shows on the status page.
 *   - Packets do not go through TinyUSB's transfers, which finish in the main loop (about 850 passes a second, less
 *     while an app draws). They are moved in the USB interrupt on every SOF (1 ms, or 125 us at high speed; the SOF
 *     interrupt is on while a stream runs): the OUT packet that arrived in the last frame is read from the FIFO.
 *     IN packets are loaded on the IN endpoint's own interrupt, as a packet leaves (service_in), which
 *     musb_enaga.h passes here, not to TinyUSB; the OUT endpoint's interrupt stays off. The core's endpoint registers are reached through INDEX, which TinyUSB also
 *     uses, so it is saved and restored.
 *   - Out (computer -> unit): a ring of frames, filled here and read by the audio interrupt (usb_audio_read). The
 *     computer's clock and the codec's crystal differ by some ppm, so the read is resampled by a ratio that keeps
 *     the ring near USB_OUT_TARGET frames (linear interpolation; the ratio follows the smoothed fill). A ring that
 *     runs dry gives silence and fills to the target again before playing.
 *   - In (unit -> computer): a ring filled by the audio interrupt (usb_audio_write) and emptied here, 48 frames a
 *     packet (6 at high speed), one more or fewer when the ring drifts from USB_IN_TARGET, which is what an asynchronous endpoint does: the
 *     computer follows the sizes. Until the ring has filled, packets carry silence.
 *   - Both rings' levels are taken at a steady phase (frames_since), so the 1 ms packets against the 1.33 ms
 *     blocks do not look like clock drift. */

#define USB_OUT_RING    1024u                  /* frames, a power of two */
#define USB_OUT_TARGET  176u                   /* 3.7 ms: a 64-frame block plus margin at 1000 ppm off */
#define USB_IN_RING     1024u
#define USB_IN_TARGET   128u                   /* two audio blocks */
#define USB_IN_SLACK    12u
#define CYCLES_PER_FRAME (TICKS_PER_MS / 48u)
#define FRAME_BYTES     4u                     /* 16-bit left, 16-bit right: a pair, one word */
#define IN_PAIRS        9u                     /* to the computer at high speed: Main and Out 1-8, a frame 9 words */
#define BLOCK           64u                    /* the audio block (AUDIO_FRAMES): what usb_audio_write gets */
#define NO_ITF          0xFFu

static u8 itf_control, itf_out = 2, itf_in = 3, itf_all = NO_ITF;   /* the interfaces at the speed configured */
static u8 high_speed;                          /* a packet every microframe: 6 frames, not 48 */

static u32 out_ring[USB_OUT_RING];                         /* frames: left in the low half, right in the high */
/* The IN ring: IN_PAIRS words a frame, Main first then Out 1-8, each word a pair as above. At full speed only Main is
 * written and sent. usb_audio_write writes whole blocks: in_head moves BLOCK at a time from 0 and the ring is a
 * multiple of BLOCK, so a block never wraps. */
static u32 in_ring[USB_IN_RING * IN_PAIRS];
static float out_sends[ENAGA_USB_OUTPUTS][2 * BLOCK];       /* Out 1-8 for this block (usb_audio_send) */
static u32 sent;                                           /* the Outs added to this block: bit k for Out k + 1 */
static volatile u32 out_head, out_tail, in_head;
static volatile u8 out_alt, out_primed;
static float out_pos, out_fill, out_ratio = 1.0f;          /* audio interrupt only */
static volatile u32 out_arrived, in_written;               /* wall_cycles at the last OUT packet, the last block written */

/* The streams to the computer, each its own interface and endpoint, reading the one IN ring from its own tail:
 * stereo (Main), at both speeds, for any program; and at high speed all 18 channels (Main and Out 1-8), for programs
 * that open the device themselves (Windows' shared mode takes at most eight channels). Both may run at once. They
 * were alternate settings of one interface until Windows switched it under a running stereo stream when another
 * program asked for 18 channels, and once blue-screened (unit step 27). */
enum { IN_MAIN, IN_ALL, IN_STREAMS };
struct in_stream {
    u8 ep;                                     /* endpoint number */
    u8 pairs;                                  /* words a frame sent: 1 (Main) or IN_PAIRS */
    volatile u8 alt, primed;
    u8 loaded;                                 /* has loaded its first packet */
    volatile u32 tail;
    float level;                               /* USB interrupt only: the ring's level for it, averaged */
    u32 late, underruns;                       /* this stream's, for its end's log line */
    u32 long_run;                              /* long packets in a row (USB_AUDIO_IN_SIZES) */
    const char *name;                          /* in the log: "USB AUDIO <name> ON" */
    const tusb_desc_endpoint_t *desc;
};
static struct in_stream ins[IN_STREAMS] = {
    {USB_AUDIO_EP_IN & 0x0F, 1, 0, 0, 0, 0, 0.0f, 0, 0, 0, "IN", 0},
    {USB_AUDIO_EP_ALL & 0x0F, IN_PAIRS, 0, 0, 0, 0, 0.0f, 0, 0, 0, "IN18", 0},
};

/* Ring levels at a steady phase. Packets come every 1 ms (48 frames) and blocks every 1.33 ms (64 frames), so a ring's
 * raw count saw-tooths by up to a block depending on which came last. Counting the frames the other side has made or
 * used since its last packet or block, at 48 a millisecond, takes the saw-tooth out. */
static u32 frames_since(u32 tsc)
{
    u32 n = (wall_cycles() - tsc) / CYCLES_PER_FRAME;
    return n > 64u ? 64u : n;
}

u32 usb_audio_out_packets, usb_audio_out_overruns, usb_audio_out_underruns;
u32 usb_audio_in_packets, usb_audio_in_late, usb_audio_in_underruns;
float usb_audio_out_ratio;                    /* the resampling ratio in use, for the status page and tests */

int usb_audio_out_streaming(void) { return out_alt; }
int usb_audio_in_streaming(void) { return ins[IN_MAIN].alt || ins[IN_ALL].alt; }

/* ---- the audio interrupt's side ---- */

static float sample(u32 frame, int right)
{
    return (float)(int16_t)(right ? frame >> 16 : frame) * (1.0f / 32768.0f);
}

void usb_audio_read(float *in, u32 frames)    /* audio interrupt: the computer's audio, or silence */
{
    u32 i, avail = out_head - out_tail;
    float level = (float)avail + (float)frames_since(out_arrived);   /* the level just after the last packet, less
                                                    the frames taken since: avail falls as the time since it grows */
    if (!out_alt || (!out_primed && avail < USB_OUT_TARGET)) {
        for (i = 0; i < 2 * frames; i++) in[i] = 0.0f;
        return;
    }
    if (!out_primed) { out_primed = 1; out_pos = 0.0f; out_fill = level; out_ratio = 1.0f; }
    out_fill += (level - out_fill) * (1.0f / 32.0f);       /* smoothed over about 32 blocks (43 ms) */
    out_ratio = 1.0f + (out_fill - (float)USB_OUT_TARGET) * 2e-5f;
    if (out_ratio > 1.002f) out_ratio = 1.002f;            /* 2000 ppm either way */
    if (out_ratio < 0.998f) out_ratio = 0.998f;
    usb_audio_out_ratio = out_ratio;
    if ((float)avail < out_pos + out_ratio * (float)frames + 2.0f) {   /* dry: silence, then fill again */
        out_primed = 0;
        usb_audio_out_underruns++;
        for (i = 0; i < 2 * frames; i++) in[i] = 0.0f;
        return;
    }
    for (i = 0; i < frames; i++) {
        u32 k = (u32)out_pos;
        float t = out_pos - (float)k;
        u32 a = out_ring[(out_tail + k) % USB_OUT_RING], b = out_ring[(out_tail + k + 1) % USB_OUT_RING];
        in[2 * i] = sample(a, 0) + (sample(b, 0) - sample(a, 0)) * t;
        in[2 * i + 1] = sample(a, 1) + (sample(b, 1) - sample(a, 1)) * t;
        out_pos += out_ratio;
    }
    {
        u32 used = (u32)out_pos;
        out_tail += used;
        out_pos -= (float)used;
    }
}

/* Audio interrupt, each block while no app takes the computer's audio: the ring is kept at its target, so it never
 * fills (every packet counted an overrun: 1,729 on the unit, 2026-11-25) and an app choosing USB input later starts
 * at once on recent frames, not old ones. */
void usb_audio_unread(void)
{
    u32 head = out_head;
    out_primed = 0;
    if (head - out_tail > USB_OUT_TARGET) out_tail = head - USB_OUT_TARGET;
}

/* A frame's two samples as one word, left in the low half: x * 2^31 truncated to a word, its top 16 bits. The
 * conversion is SPTRUNC, which saturates at +-full scale (beyond +-1.0 clips; NaN gives full scale): 4 cycles a
 * frame where the codec's bit-level conversion (to_word, audio.c) took 21 in this loop (emulator, 2026-11-27). */
static inline u32 pair(const float *lr)
{
    return (u32)(int)(lr[0] * 2147483648.0f) >> 16 | ((u32)(int)(lr[1] * 2147483648.0f) & 0xFFFF0000u);
}

/* Audio context, from the app's callback: Out `out` (1-8) gains `frames` frames for this block. The first call for an
 * Out copies (and zeroes what it does not cover), later ones add. Nothing while no computer records at high speed. */
void usb_audio_send(u32 out, const float *stereo, u32 frames)
{
    u32 i, bit = 1u << (out - 1u);
    float *to;
    if (out - 1u >= ENAGA_USB_OUTPUTS || !ins[IN_ALL].alt || !audio_in_callback || !stereo) return;
    if (frames > BLOCK) frames = BLOCK;
    to = out_sends[out - 1u];
    if (sent & bit) {
        for (i = 0; i < 2 * frames; i++) to[i] += stereo[i];
    } else {
        for (i = 0; i < 2 * frames; i++) to[i] = stereo[i];
        for (; i < 2 * BLOCK; i++) to[i] = 0.0f;
        sent |= bit;
    }
}

int usb_audio_outputs(void) { return ins[IN_ALL].alt ? (int)ENAGA_USB_OUTPUTS : 0; }

/* Audio interrupt, after the app's callback: the block into the IN ring, Main from `out` and, at high speed, each Out
 * from its sends or silence. Unrolled, as audio_isr: GCC overlaps passes of a float loop only when unrolled. */
/* What the IN stream costs, in CPU cycles: usb_audio_write (each block, in the audio interrupt) and load_in (each
 * packet, in the USB interrupt), the last and the highest since the stream started (STATUS USB_AUDIO_COST). */
u32 usb_audio_write_cycles, usb_audio_write_peak, usb_audio_load_cycles, usb_audio_load_peak;

/* One pair's block into its column of the IN ring (every IN_PAIRS words). Unrolled by hand, four frames a pass, so
 * GCC schedules them together on both sides of the CPU (optimize("unroll-loops") here left the loop alone, or with
 * the loop inline in usb_audio_write hit an internal compiler error). */
static void column(u32 *__restrict w, const float *__restrict from)
{
    u32 i;
    for (i = 0; i < BLOCK; i += 4, w += 4 * IN_PAIRS, from += 8) {
        u32 a = pair(from), b = pair(from + 2), c = pair(from + 4), d = pair(from + 6);
        w[0] = a; w[IN_PAIRS] = b; w[2 * IN_PAIRS] = c; w[3 * IN_PAIRS] = d;
    }
}

/* Audio interrupt, after the app's callback: the block into the IN ring, Main from `out` and, while the computer
 * records all 18 channels, each Out from its sends or silence. */
void usb_audio_write(const float *out, u32 frames)
{
    u32 i, k, mask = sent, *f, start = tsc_read();
    sent = 0;
    if (!ins[IN_MAIN].alt && !ins[IN_ALL].alt) return;
    for (k = 0; k < IN_STREAMS; k++)
        if (frames != BLOCK || (ins[k].alt && in_head - ins[k].tail + BLOCK > USB_IN_RING)) {   /* not being taken */
            usb_audio_in_underruns++;
            usb_audio_in_skipped++;
            return;
        }
    {
        u32 now = wall_cycles(), gap = in_head ? (now - in_written) / (TICKS_PER_MS / 1000u) : 0;
        if (gap > usb_audio_write_gap_us) usb_audio_write_gap_us = gap;
    }
    f = &in_ring[(in_head % USB_IN_RING) * IN_PAIRS];
    column(f, out);
    if (ins[IN_ALL].alt)
        for (k = 0; k < ENAGA_USB_OUTPUTS; k++) {
            if (mask & 1u << k) column(f + 1 + k, out_sends[k]);
            else for (i = 0; i < BLOCK; i++) f[1 + k + i * IN_PAIRS] = 0;
        }
    in_head += BLOCK;
    in_written = wall_cycles();
    usb_audio_write_cycles = tsc_read() - start;
    if (usb_audio_write_cycles > usb_audio_write_peak) usb_audio_write_peak = usb_audio_write_cycles;
}

/* ---- the USB interrupt's side, every SOF ---- */

static musb_regs_t *const musb = (musb_regs_t *)(ENAGA_USB0 + 0x400);

static void service_out(void)
{
    musb_ep_csr_t *csr = &musb->indexed_csr;
    musb->index = USB_AUDIO_EP_OUT & 0x0F;
    if (csr->rx_csrl & MUSB_RXCSRL1_OVER) { csr->rx_csrl &= (u8)~MUSB_RXCSRL1_OVER; usb_audio_out_overruns++; }
    while (csr->rx_csrl & MUSB_RXCSRL1_RXRDY) {
        u32 bytes = csr->rx_count, n = bytes / FRAME_BYTES, i;
        volatile uint32_t *fifo = &musb->fifo[USB_AUDIO_EP_OUT & 0x0F];
        if (out_head - out_tail + n > USB_OUT_RING) { usb_audio_out_overruns++; n = 0; }
        for (i = 0; i < bytes / FRAME_BYTES; i++) {
            u32 frame = *fifo;
            if (i < n) out_ring[(out_head + i) % USB_OUT_RING] = frame;
        }
        for (i = 0; i < bytes % FRAME_BYTES; i++) (void)*(volatile u8 *)fifo;
        out_head += n;
        out_arrived = wall_cycles();
        csr->rx_csrl = 0;                      /* the slot is free */
        usb_audio_out_packets++;
    }
}

static void load_in(struct in_stream *s)       /* one packet into a free FIFO half; INDEX at s->ep */
{
    volatile uint32_t *fifo = &musb->fifo[s->ep];
    u32 start = tsc_read(), n = high_speed ? 6u : 48u, i, avail = in_head - s->tail;
    u32 level = avail + frames_since(in_written);
    if (!s->primed && level >= USB_IN_TARGET) {      /* start at the target: the oldest frames beyond it go */
        s->primed = 1;
        s->tail += level - USB_IN_TARGET < avail ? level - USB_IN_TARGET : 0;
        avail = in_head - s->tail;
        level = USB_IN_TARGET;
        s->level = (float)USB_IN_TARGET;
    }
    if (s->primed) {
        /* Averaged over about 32 packets: a SOF served late (behind the app's callback) makes the ring look a packet
         * fuller for a moment, which is not drift. */
        s->level += ((float)level - s->level) * (high_speed ? 1.0f / 256.0f : 1.0f / 32.0f);   /* 32 ms */
        if (s->level > (float)(USB_IN_TARGET + USB_IN_SLACK)) n++;     /* the codec runs fast against the computer */
        else if (s->level < (float)(USB_IN_TARGET - USB_IN_SLACK)) n--;
        if (avail < n) {
            s->primed = 0; s->underruns++; usb_audio_in_underruns++; usb_audio_in_starved++;
            usb_audio_starved_at[0] = (u32)(s - ins); usb_audio_starved_at[1] = avail; usb_audio_starved_at[2] = level;
            usb_audio_starved_at[3] = (u32)s->level; usb_audio_starved_at[4] = frames_since(in_written);
        }
    }
    if (!s->primed) {
        for (i = 0; i < n * s->pairs; i++) *fifo = 0;
    } else if (s->pairs == IN_PAIRS) {         /* 9 words a frame, Main and Out 1-8 */
        u32 tail = s->tail;
        for (i = 0; i < n; i++, tail++) {
            const u32 *p = &in_ring[(tail % USB_IN_RING) * IN_PAIRS];
            fifo[0] = p[0]; fifo[0] = p[1]; fifo[0] = p[2]; fifo[0] = p[3]; fifo[0] = p[4];
            fifo[0] = p[5]; fifo[0] = p[6]; fifo[0] = p[7]; fifo[0] = p[8];
        }
        s->tail = tail;
    } else {                                   /* Main alone */
        u32 tail = s->tail;
        for (i = 0; i < n; i++, tail++) *fifo = in_ring[(tail % USB_IN_RING) * IN_PAIRS];
        s->tail = tail;
    }
    {
        u32 k = (u32)(s - ins), nominal = high_speed ? 6u : 48u;
        if (musb->indexed_csr.tx_csrl & MUSB_TXCSRL1_UNDRN) usb_audio_in_missed[k]++;   /* cleared by the write below */
        if (s->primed && n + 1 >= nominal && n <= nominal + 1) usb_audio_in_sizes[k][n + 1 - nominal]++;
        if (s->primed && n == nominal + 1) {
            if (++s->long_run == 2) usb_audio_in_long_runs[k]++;
            if (s->long_run > usb_audio_in_long_max[k]) usb_audio_in_long_max[k] = s->long_run;
        } else {
            s->long_run = 0;
        }
    }
    musb->indexed_csr.tx_csrl = MUSB_TXCSRL1_TXRDY;
    s->loaded = 1;
    usb_audio_in_packets++;
    usb_audio_load_cycles = tsc_read() - start;
    if (usb_audio_load_cycles > usb_audio_load_peak) usb_audio_load_peak = usb_audio_load_cycles;
}

/* The IN FIFO, double-buffered, is kept full, and each packet is loaded just after the host's token has taken one:
 * the endpoint's transmit interrupt comes when TXPKTRDY goes from 1 to 0, which for a full FIFO is a packet
 * leaving (usb_audio_tx_isr, taken from the wrapper in musb_enaga.h before TinyUSB sees it). The host takes one a
 * (micro)frame, the older, with both halves ready. POWER.ISOUPDATE stays off: holding each packet until the next
 * SOF lost four packets as two babbles now and then, both halves let go at one SOF (unit steps 30-31: about 22 a
 * minute on stereo alone, none in 625 s without it).
 * Loading on the SOF instead overlapped the token whenever the host asked a few microseconds after it, and the core
 * then sent babble for the whole stream: half of Windows' 18-channel starts at high speed, in streaks with the
 * token's place in the microframe, stereo's short load rarely (unit steps 26-29, docs/design.md "Feeding the IN
 * FIFO on the unit"). Waiting in the SOF for the token cured it at up to a third of the processor; the interrupt
 * costs two interrupts a packet, about 3 us each.
 *
 * The SOF clears an underrun (UNDERRUN, counted as late once the stream has loaded a packet) and loads only into an
 * empty FIFO: the first packet of a stream, or after the host stopped asking. The load frees the other half at
 * once, whose interrupt fills it. */
static void service_in(struct in_stream *s)
{
    musb_ep_csr_t *csr = &musb->indexed_csr;
    u8 csrl;
    musb->index = s->ep;
    csrl = csr->tx_csrl;
    if (csrl & MUSB_TXCSRL1_UNDRN) {         /* cleared without writing TXPKTRDY back, which would commit a packet */
        csr->tx_csrl = (u8)(csrl & ~(MUSB_TXCSRL1_UNDRN | MUSB_TXCSRL1_TXRDY));
        if (s->loaded) { s->late++; usb_audio_in_late++; }   /* not a token before the first SOF loaded anything
                                              * (at high speed a host may ask in the microframe of SET_INTERFACE) */
    }
    if (!(csr->tx_csrl & MUSB_TXCSRL1_FIFONE)) load_in(s);
}

/* USB interrupt: a packet left a full IN FIFO (`bits`, the wrapper's transmit bits of the IN endpoints), so the next
 * goes into the half it freed, well before the next token. */
void usb_audio_tx_isr(unsigned bits)
{
    u8 index = musb->index;
    u32 k;
    for (k = 0; k < IN_STREAMS; k++) {
        struct in_stream *s = &ins[k];
        if (!(bits & 1u << s->ep) || !s->alt) continue;
        musb->index = s->ep;
        if (!(musb->indexed_csr.tx_csrl & MUSB_TXCSRL1_TXRDY)) load_in(s);
    }
    musb->index = index;
}

static void uac_sof(uint8_t rhport, uint32_t frame)
{
    u8 index = musb->index;
    (void)rhport; (void)frame;
    if (out_alt) service_out();
    if (ins[IN_MAIN].alt) service_in(&ins[IN_MAIN]);
    if (ins[IN_ALL].alt) service_in(&ins[IN_ALL]);
    musb->index = index;
}

/* ---- the class driver ---- */

static const tusb_desc_endpoint_t *out_ep;

/* Empties the IN FIFO, both halves. FLUSHFIFO drops one packet, and TinyUSB's flush (dcd_edpt_iso_activate) repeats
 * it only while TXPKTRDY reads 1, which with double buffering means both halves full: one packet stayed behind. Windows
 * starts a recording with alternate settings 1, 0, 1 within 2.3 ms and no IN token until the last, so the packets
 * loaded meanwhile stayed. That was taken for the cause of the dead starts (unit step 26: 31 of 54 starts babble
 * from first packet to last), but with this flush they stayed (step 27: 54 of 104; service_in above). Kept:
 * a stream should not start behind old packets. FIFONOTEMPTY covers either half. */
static void flush_in(const struct in_stream *s)
{
    u8 index = musb->index, i;
    musb->index = s->ep;
    for (i = 0; i < 2 && (musb->indexed_csr.tx_csrl & MUSB_TXCSRL1_FIFONE); i++)
        musb->indexed_csr.tx_csrl = MUSB_TXCSRL1_FLUSH;
    musb->index = index;
}

static struct in_stream *in_stream(u32 itf)
{
    return itf == itf_in ? &ins[IN_MAIN] : itf == itf_all ? &ins[IN_ALL] : 0;
}

static void stop(u32 itf)
{
    struct in_stream *s = in_stream(itf);
    if (itf == itf_out) { out_alt = 0; out_primed = 0; out_head = out_tail = 0; }
    else if (s) {
        s->alt = s->primed = s->loaded = 0;
        flush_in(s);
        musb->intr_txen &= (u16)~(1u << s->ep);
        if (!ins[IN_MAIN].alt && !ins[IN_ALL].alt) in_head = 0;
    }
    if (!out_alt && !usb_audio_in_streaming()) usbd_sof_enable(0, SOF_CONSUMER_AUDIO, false);
}

static void uac_init(void) {}

static void uac_reset(uint8_t rhport)
{
    (void)rhport;
    u32 k;
    out_alt = out_primed = 0;
    out_head = out_tail = in_head = 0;
    out_ep = 0;
    for (k = 0; k < IN_STREAMS; k++) { ins[k].alt = ins[k].primed = ins[k].loaded = 0; ins[k].desc = 0; }
}

static uint16_t uac_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_len)
{
    const uint8_t *p = (const uint8_t *)itf, *end = p + max_len;
    high_speed = tud_speed_get() == TUSB_SPEED_HIGH;   /* set after the bus reset's uac_reset, before this */
    itf_control = high_speed ? 2 : 0;
    itf_out = high_speed ? 3 : 2;
    itf_in = high_speed ? 4 : 3;
    itf_all = high_speed ? 5 : NO_ITF;
    if (itf->bInterfaceClass != TUSB_CLASS_AUDIO || itf->bAlternateSetting != 0) return 0;
    if (high_speed && itf->bInterfaceSubClass == AUDIO_SUBCLASS_CONTROL && itf->bInterfaceNumber == itf_control) {
        p = tu_desc_next(p);                   /* the UAC2 AudioControl interface: its entities, no endpoint */
        while (p < end && tu_desc_type(p) == TUSB_DESC_CS_INTERFACE) p = tu_desc_next(p);
        return (uint16_t)(p - (const uint8_t *)itf);
    }
    if (itf->bInterfaceSubClass != AUDIO_SUBCLASS_STREAMING ||
        (itf->bInterfaceNumber != itf_out && !in_stream(itf->bInterfaceNumber)))
        return 0;
    {
        const tusb_desc_endpoint_t *ep = 0;
        p = tu_desc_next(p);                   /* past alternate setting 0, which has no endpoints */
        while (p < end && tu_desc_type(p) != TUSB_DESC_INTERFACE_ASSOCIATION &&
               !(tu_desc_type(p) == TUSB_DESC_INTERFACE &&
                 ((const tusb_desc_interface_t *)p)->bInterfaceNumber != itf->bInterfaceNumber)) {
            if (tu_desc_type(p) == TUSB_DESC_ENDPOINT && !ep) ep = (const tusb_desc_endpoint_t *)p;   /* alternate 1 */
            p = tu_desc_next(p);
        }
        if (ep) {
            if (itf->bInterfaceNumber == itf_out) out_ep = ep; else in_stream(itf->bInterfaceNumber)->desc = ep;
            TU_ASSERT(usbd_edpt_iso_alloc(rhport, ep->bEndpointAddress, tu_edpt_packet_size(ep)), 0);
        }
    }
    return (uint16_t)(p - (const uint8_t *)itf);
}

static int put_dec(char *line, int n, u32 v)    /* v in decimal at line[n]; returns the end */
{
    char digits[10];
    int k = 0;
    do { digits[k++] = (char)('0' + v % 10u); v /= 10u; } while (v && k < 5);
    while (k) line[n++] = digits[--k];
    return n;
}

/* A request refused: logged (the first few), and a stall. */
static bool refuse(tusb_control_request_t const *request)
{
    static const char hex[] = "0123456789ABCDEF";
    static u32 logged;
    char line[] = "USB REQ tt rr vvvv iiii";
    u32 fields[4] = {request->bmRequestType, request->bRequest, request->wValue, request->wIndex};
    int at[4] = {8, 11, 14, 19}, digits[4] = {2, 2, 4, 4}, f, d;
    if (logged >= 8) return false;
    logged++;
    for (f = 0; f < 4; f++)
        for (d = 0; d < digits[f]; d++) line[at[f] + d] = hex[(fields[f] >> (4 * (digits[f] - 1 - d))) & 15];
    log_line(line);
    return false;
}

/* The sampling frequency control of an endpoint (UAC1 5.2.3.2.3.1): 3 bytes, little-endian Hz. One rate. */
static bool sampling_frequency(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    static uint8_t rate[3];
    if (request->wLength != 3) return refuse(request);
    if (request->bRequest == AUDIO10_CS_REQ_SET_CUR) {
        if (stage == CONTROL_STAGE_SETUP) return tud_control_xfer(rhport, request, rate, 3);
        if (stage == CONTROL_STAGE_DATA && (rate[0] | rate[1] << 8 | rate[2] << 16) != 48000u)
            refuse(request);                  /* logged; accepted all the same, as refusing mid-transfer would hang */
        return true;
    }
    if (request->bRequest == AUDIO10_CS_REQ_GET_CUR || request->bRequest == AUDIO10_CS_REQ_GET_MIN ||
        request->bRequest == AUDIO10_CS_REQ_GET_MAX || request->bRequest == AUDIO10_CS_REQ_GET_RES) {
        if (stage != CONTROL_STAGE_SETUP) return true;
        rate[0] = 48000u & 0xFF; rate[1] = (48000u >> 8) & 0xFF; rate[2] = 0;
        if (request->bRequest == AUDIO10_CS_REQ_GET_RES) rate[0] = rate[1] = 0;   /* no steps: one rate */
        return tud_control_xfer(rhport, request, rate, 3);
    }
    return refuse(request);
}

/* The clock source's controls (UAC2 5.2.5.1), entity 1 of the high-speed AudioControl interface: the sampling
 * frequency (CUR, 4 bytes; RANGE, one subrange) and its validity (CUR, 1 byte). */
static bool clock_request(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    static uint8_t reply[14];
    u32 selector = tu_u16_high(request->wValue), n = 0, i;
    if (tu_u16_high(request->wIndex) != 1 || tu_u16_low(request->wValue) != 0) return refuse(request);
    if (selector == 1 && request->bRequest == 0x01 && request->bmRequestType_bit.direction == TUSB_DIR_OUT) {
        if (request->wLength != 4) return refuse(request);
        if (stage == CONTROL_STAGE_SETUP) return tud_control_xfer(rhport, request, reply, 4);
        if (stage == CONTROL_STAGE_DATA && (reply[0] | reply[1] << 8 | reply[2] << 16 | (u32)reply[3] << 24) != 48000u)
            refuse(request);                  /* logged; taken all the same, as with UAC1 */
        return true;
    }
    if (request->bmRequestType_bit.direction != TUSB_DIR_IN) return refuse(request);
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (selector == 1 && request->bRequest == 0x01) {                    /* CUR */
        for (i = 0; i < 4; i++) reply[i] = (uint8_t)(48000u >> (8 * i));
        n = 4;
    } else if (selector == 1 && request->bRequest == 0x02) {             /* RANGE: 1 subrange, 48,000 to 48,000 */
        reply[0] = 1; reply[1] = 0;
        for (i = 0; i < 12; i++) reply[2 + i] = i < 8 ? (uint8_t)(48000u >> (8 * (i % 4))) : 0;
        n = 14;
    } else if (selector == 2 && request->bRequest == 0x01) {             /* CUR: valid */
        reply[0] = 1;
        n = 1;
    } else return refuse(request);
    return tud_control_xfer(rhport, request, reply, (uint16_t)n);
}

static bool uac_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    u32 itf = tu_u16_low(request->wIndex), alt = request->wValue;
    static uint8_t current;
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS &&
        request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_ENDPOINT &&
        (itf == USB_AUDIO_EP_OUT || itf == USB_AUDIO_EP_IN || itf == USB_AUDIO_EP_ALL) &&
        tu_u16_high(request->wValue) == 0x01)
        return sampling_frequency(rhport, stage, request);
    if (high_speed && request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS &&
        request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE && itf == itf_control)
        return clock_request(rhport, stage, request);
    if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_STANDARD ||
        request->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE || (itf != itf_out && !in_stream(itf)))
        return stage == CONTROL_STAGE_SETUP ? refuse(request) : false;
    if (request->bRequest == TUSB_REQ_GET_INTERFACE) {
        if (stage != CONTROL_STAGE_SETUP) return true;
        current = itf == itf_out ? out_alt : in_stream(itf)->alt;
        return tud_control_xfer(rhport, request, &current, 1);
    }
    if (request->bRequest != TUSB_REQ_SET_INTERFACE) return false;
    if (stage != CONTROL_STAGE_SETUP) return true;
    if (alt > 1) return false;
    {
        struct in_stream *in = in_stream(itf);
        const tusb_desc_endpoint_t *ep = in ? in->desc : out_ep;
        int k;
        u32 gie = irq_global_disable();
        int was_streaming = in ? in->alt : out_alt;
        stop(itf);
        if (alt && ep) {
            u8 index = musb->index;
            usbd_edpt_iso_activate(rhport, ep);
            musb->index = tu_edpt_number(ep->bEndpointAddress);
            if (in) {
                musb->indexed_csr.tx_csrh |= 0x20;                       /* TXCSRH MODE: transmit */
                musb->intr_txen |= (u16)(1u << in->ep);                  /* usb_audio_tx_isr */
                musb->power &= (u8)~MUSB_POWER_ISOUP;                      /* see service_in */
                in->tail = in_head;                    /* empty: it fills to USB_IN_TARGET before it sends audio */
                in->late = in->underruns = 0;
                usb_audio_write_peak = usb_audio_load_peak = 0;
                in->alt = 1;
            } else {
                musb->intr_rxen &= (u16)~(1u << tu_edpt_number(ep->bEndpointAddress));
                out_alt = 1;
            }
            musb->index = index;
            usbd_sof_enable(rhport, SOF_CONSUMER_AUDIO, true);
        }
        if (gie) irq_global_enable();
        if (!in) log_line(alt ? "USB AUDIO OUT ON" : "USB AUDIO OUT OFF");
        else {
            char line[32] = "USB AUDIO ";
            int n = 10;
            for (k = 0; in->name[k]; k++) line[n++] = in->name[k];
            line[n++] = ' ';
            if (alt) { line[n++] = 'O'; line[n++] = 'N'; }
            else { line[n++] = 'O'; line[n++] = 'F'; line[n++] = 'F'; }
            line[n] = 0;
            log_line(line);
            if (!alt && was_streaming) {           /* the stream's underruns (UNDERRUN) and ring gaps */
                n -= 3;
                line[n++] = 'L';
                n = put_dec(line, n, in->late);
                line[n++] = ' '; line[n++] = 'U';
                n = put_dec(line, n, in->underruns);
                line[n] = 0;
                log_line(line);
            }
        }
    }
    return tud_control_status(rhport, request);
}

static bool uac_xfer(uint8_t rhport, uint8_t ep, xfer_result_t result, uint32_t bytes)
{
    (void)rhport; (void)ep; (void)result; (void)bytes;
    return true;                               /* never: the endpoints are served on SOF */
}

static const usbd_class_driver_t uac_driver = {
    .name = "ENAGA AUDIO",
    .init = uac_init,
    .deinit = 0,
    .reset = uac_reset,
    .open = uac_open,
    .control_xfer_cb = uac_control,
    .xfer_cb = uac_xfer,
    .xfer_isr = 0,
    .sof = uac_sof,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *count)
{
    *count = 1;
    return &uac_driver;
}

/* Where the IN underruns come from (unit session 20: 12 in 30 s of recording at 70 % load, none on the emulator):
 * blocks usb_audio_write skipped, packets load_in found too few frames for, the longest wait between two blocks
 * (the audio interrupt's writes, in microseconds), and at the last starved packet the stream, its frames
 * available, level, smoothed level and the frames since the last block. STATUS USB_AUDIO_IN_DEBUG. */
u32 usb_audio_in_skipped, usb_audio_in_starved, usb_audio_write_gap_us;
u32 usb_audio_starved_at[5];
/* Session 22: recordings had gaps of 7 zero frames, or runs of 5 to 8 times 7, with none of the above moving, and
 * 7 frames is the bigger packet the level sends at high speed. So, per stream (Main, Multitrack), the packets sent
 * one frame short, at the nominal size and one frame long; the runs of two or more long packets in a row and the
 * longest; and underruns the core flagged (UNDRN) that a packet loaded on the transmit interrupt cleared before
 * the SOF could count them as late. STATUS USB_AUDIO_IN_SIZES. */
u32 usb_audio_in_sizes[2][3], usb_audio_in_long_runs[2], usb_audio_in_long_max[2], usb_audio_in_missed[2];
