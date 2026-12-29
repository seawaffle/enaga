#include "hal.h"

/* SD card on MMCSD0 (0x01C40000), polled, multi-block transfers with the data by EDMA (below), at 46.5 MHz when
 * the card and the board take it (docs/hardware.md "SD card"). The controller
 * set-up is the original firmware's: PINMUX10 nibbles 0-5 = MMCSD0 pins, nibbles 6-7
 * = GP4[0] card detect and GP4[1] (driven low); PSC0 module 5; MMCCTL reset, MMCCLK rate 232 (186 MHz /
 * 466 = 399 kHz for identification), MMCTOR/MMCTOD maximum, resets released, clock enabled. The card
 * initialisation (CMD0, CMD8, ACMD41, CMD2, CMD3, CMD7, ACMD6, CMD16) is the SD specification's, written from
 * the SD and C6748 register descriptions; it has mounted cards and loaded apps on the unit. Register bits use
 * TI's names (StarterWare hw_mmcsd.h). MMCST0 clears on read, so every
 * read is accumulated in `status` and a flag stays pending until the wait that wants it consumes it:
 * DATDNE can arrive in the same read as the last DRRDY. A write ends with DATDNE (which the manual says waits
 * for the CRC check and the programming, SPRUH79C Table 25-8 note) and then CMD13 until the card reports the
 * tran state, as the original firmware does; BSYDNE is never waited for, because the controller only raises
 * it for a command sent with BSYEXP (SPRUH79C 25.2.9.7.6). No command sets PPLEN: the original firmware drives
 * CMD open-drain throughout, so that is the setting known to work on this board. */
#define MMC   0x01C40000u
#define MMCCTL    0x00
#define MMCCLK    0x04
#define MMCST0    0x08
#define MMCST1    0x0C
#define MMCIM     0x10
#define MMCTOR    0x14
#define MMCTOD    0x18
#define MMCBLEN   0x1C
#define MMCNBLK   0x20
#define MMCDRR    0x28
#define MMCDXR    0x2C
#define MMCCMD    0x30
#define MMCARGHL  0x34
#define MMCRSP01  0x38
#define MMCRSP23  0x3C
#define MMCRSP45  0x40
#define MMCRSP67  0x44
#define MMCFIFOCTL 0x74

#define ST0_DATDNE 0x0001
#define ST0_BSYDNE 0x0002
#define ST0_RSPDNE 0x0004
#define ST0_TOUTRD 0x0008
#define ST0_TOUTRS 0x0010
#define ST0_CRCWR  0x0020
#define ST0_CRCRD  0x0040
#define ST0_CRCRS  0x0080
#define ST0_DXRDY  0x0200
#define ST0_DRRDY  0x0400
#define ST0_ERRORS (ST0_TOUTRD | ST0_TOUTRS | ST0_CRCWR | ST0_CRCRD | ST0_CRCRS)

#define CMD_BSYEXP 0x0100
#define RSP_NONE   0x0000
#define RSP_48     0x0200          /* R1, R6, R7 */
#define RSP_136    0x0400          /* R2 */
#define RSP_48NOCRC 0x0600         /* R3 */
#define CMD_DTRW   0x0800
#define CMD_WDATX  0x2000
#define CMD_INITCK 0x4000
#define CMD_DCLR   0x8000
#define CMD_DMATRIG 0x10000

/* Data by EDMA, as the original firmware moves it (smpltrek-re docs/04-hardware-access.md, "SD card"): channel 16
 * takes the receive FIFO's 64 bytes at each MMCSD0 receive event, channel 17 fills the transmit FIFO at each transmit
 * event, AB-synchronised (ACNT 4, BCNT 16), CCNT 8 a sector; the command carries DMATRIG. The CPU only waits, so the
 * card keeps moving while interrupts (the app's audio) run, where the CPU copying the FIFO stalled it. The channels'
 * completions (TCC 16, 17) are polled, never enabled as interrupts. Reads go straight into a buffer that starts on a
 * cache line (128 bytes), invalidated around the transfer; any other buffer of several sectors goes through an aligned
 * buffer and is copied. Writes come straight from any word-aligned buffer, written back from the caches first.
 *
 * On a unit the first version never completed a transfer (2026-12-09): every read timed out with DRRDY and TRNDNE
 * set, the last of the data still in the FIFO. Probably an event left over from a read by the CPU, which the channel
 * takes as its first as soon as it is enabled: ER keeps events of channels that are off. So ER is cleared before
 * each transfer. And a transfer that fails without the controller reporting an error on the bus is done again by the
 * CPU; if that works, EDMA is at fault and stays off until the next start (sd_dma 0, its registers in sd_dma_fault).
 * Writes go by EDMA only after a read has. A write command waits in the controller until its FIFO has data, and given
 * up there it leaves the card silent: if EDMA hasn't moved anything in WRITE_START_MS, the CPU fills the FIFO of the
 * command under way instead, and EDMA stays off. */
#define WRITE_START_MS 50u
#define EDMA_EMR     (EDMA + 0x0300)
#define EDMA_S1_ER   (EDMA + 0x2200)
#define EDMA_S1_ECR  (EDMA + 0x2208)
#define EDMA_S1_EER  (EDMA + 0x2220)
#define EDMA_S1_SER  (EDMA + 0x2238)
#define EDMA_EMCR    (EDMA + 0x0308)
#define EDMA_DRAE1   (EDMA + 0x0348)
#define EDMA_S1_EECR (EDMA + 0x2228)
#define EDMA_S1_EESR (EDMA + 0x2230)
#define EDMA_S1_SECR (EDMA + 0x2240)
#define EDMA_S1_IPR  (EDMA + 0x2268)
#define EDMA_S1_ICR  (EDMA + 0x2270)
#define PARAM(n)     (EDMA + 0x4000 + 0x20 * (n))
#define CH_RX 16u
#define CH_TX 17u
#define LINE  128u                                   /* L2's line: a buffer EDMA fills must own its lines */

static int high_capacity, card_ready;
static u32 rca;
u32 sd_sectors;                            /* the card's size in 512-byte sectors, from its CSD (0: unknown) */
u32 sd_csd[4];
static u32 status;                 /* MMCST0 bits seen since the command was issued and not yet consumed */
static u32 last_st;                /* what the last command's wait returned, for the error report */
int sd_error;
u32 sd_error_status;
void (*sd_wait_hook)(void);
u64 sd_wait_ticks;                         /* STATUS CARD_TIME: in the waits on the card, given way in them included */
int sd_cpu_moving;                         /* in a transfer the CPU moves, 64 bytes at each FIFO flag */
int sd_io_error;
u32 sd_io_command;
u32 sd_io_status1;
u32 sd_io_status;
u32 sd_write_slowest;
u32 sd_reads, sd_writes;                   /* sectors moved without error since start-up */
u32 sd_last_command;                       /* the index of the last command sent */
int sd_dma = 1;                            /* 1: data by EDMA; 0 once EDMA failed where the CPU succeeded */
u32 sd_dma_fault[9];                       /* the last transfer EDMA failed: code (9: wrong data) << 16 | command, MMCST0, MMCST1, ER, EER,
                                            * EMR, SER, the CCNT left and the data address reached */
u32 sd_dma_reads, sd_dma_writes;           /* sectors moved by EDMA */
int sd_high_speed;                         /* the card switched to high speed and clocked at 46.5 MHz */
u32 sd_clock_khz;                          /* the data clock now */
static int high_speed_failed;              /* an error at 46.5 MHz: the next sd_init stays at default speed */
static int dma_owned;                      /* EDMA powered and channels 16, 17 in the DSP's shadow region */

int sd_present(void) { return !(gpio_read_bank16(4) & 1); }

static u32 wait_status(u32 want, u32 timeout_ms)
{
    u32 st, start = timer_ticks();
    for (;;) {
        if (sd_wait_hook) sd_wait_hook();
        status |= REG32(MMC + MMCST0);
        if (status & (want | ST0_ERRORS)) {
            st = status;
            status &= ~want;                     /* errors stay until the next command resets them */
            sd_wait_ticks += timer_ticks() - start;
            return st;
        }
        if (timer_ticks() - start > timeout_ms * TICKS_PER_MS) {
            sd_wait_ticks += timer_ticks() - start;
            return status | ST0_TOUTRS;
        }
    }
}

/* Send a command; returns the MMCST0 bits seen, with ST0_RSPDNE set and no error on success. */
static u32 command_within(u32 index, u32 arg, u32 flags, u32 timeout_ms)
{
    status = 0;
    sd_last_command = index;
    (void)REG32(MMC + MMCST0);                 /* drop what the previous transaction left behind */
    REG32(MMC + MMCARGHL) = arg;
    REG32(MMC + MMCCMD) = (index & 0x3F) | flags;
    last_st = wait_status(ST0_RSPDNE, timeout_ms);
    return last_st;
}
static u32 command(u32 index, u32 arg, u32 flags) { return command_within(index, arg, flags, 500); }

static int ok(u32 st) { return (st & ST0_RSPDNE) && !(st & ST0_ERRORS); }
/* A data-phase flag counts only without an error: a CRC error or time-out can come in the same MMCST0 read. */
static int data_ok(u32 st, u32 want) { return (st & want) && !(st & ST0_ERRORS); }
static u32 response(void) { return REG32(MMC + MMCRSP67); }   /* bits 39:8 of a 48-bit response */

static int app_command(u32 index, u32 arg, u32 flags)
{
    if (!ok(command(55, rca << 16, RSP_48))) return 0;
    return ok(command(index, arg, flags));
}

static void controller_init(void)
{
    unsigned k;
    for (k = 0; k < 6; k++) pinmux_set(10, k, 2);    /* MMCSD0 CLK, CMD, DAT0-3 */
    pinmux_set(10, 6, 8);                            /* GP4[0] card detect */
    pinmux_set(10, 7, 8);                            /* GP4[1] */
    gpio_dir_output(4, 1);
    gpio_clr(4, 1);
    psc_enable(PSC0, 5);
    REG32(MMC + MMCCTL) = 3;                         /* CMD and DAT logic in reset */
    REG32(MMC + MMCCLK) = 0;
    REG32(MMC + MMCCTL) = 3;                         /* the original firmware writes the reset twice more; kept */
    REG32(MMC + MMCCTL) = 3;
    REG32(MMC + MMCCLK) = 232;                       /* 399 kHz, clock off */
    REG32(MMC + MMCTOR) = 0x3FFFF;
    REG32(MMC + MMCTOD) = 0xFFFF;
    REG32(MMC + MMCCTL) = 0;                         /* out of reset, 1-bit bus */
    REG32(MMC + MMCCLK) = 0x100 | 232;               /* clock on */
    REG32(MMC + MMCIM) = 0;                          /* polled: no interrupts (the original firmware uses 0x7D) */
}

static int io_fail(int code, u32 st)  /* sd_read / sd_write failures, for the kernel's log */
{
    if (sd_high_speed) high_speed_failed = 1;   /* the remount that follows stays at default speed */
    sd_io_command = sd_last_command;
    sd_io_error = code;
    sd_io_status = st;
    return code;
}

/* GP4[1], which the stock firmware drives low and never changes, of unknown purpose: tried as the card's power
 * switch (unit session 2: a card that stops answering stays so across switching the unit off, until taken out).
 * The controller is held in reset with its clock off meanwhile, so the bus does not feed the card. */
static void pause_ms(u32 ms)
{
    u32 start = timer_ticks();
    while (timer_ticks() - start < ms * TICKS_PER_MS)
        if (sd_wait_hook) sd_wait_hook();
    sd_wait_ticks += timer_ticks() - start;
}

void sd_power_cycle(void)
{
    REG32(MMC + MMCCTL) = 3;
    REG32(MMC + MMCCLK) = 0;
    gpio_set(4, 1);
    pause_ms(250);
    gpio_clr(4, 1);
    pause_ms(50);
    card_ready = 0;
}

static int write_fail(int code, u32 st)   /* a write that failed: the controller's command and data logic reset,
                                              * so it is not left in the middle of a transfer */
{
    u32 ctl = REG32(MMC + MMCCTL);
    sd_io_status1 = REG32(MMC + MMCST1);
    REG32(MMC + MMCCTL) = ctl | 3;
    REG32(MMC + MMCCTL) = ctl & ~3u;
    return io_fail(code, st);
}

static int fail(int code)             /* sd_init failures are shown on the status page: step and MMCST0 bits */
{
    sd_error = code;
    sd_error_status = last_st;
    return code;
}

static void fifo_setup(int write);
static int stop(void);
int sd_read(u8 *buffer, u32 sector, u32 count);

/* CMD6 SWITCH_FUNC, function 1 (high speed) in group 1, as the original firmware asks for it (0x80FFFFF1). The
 * card answers with 64 bytes of status; byte 16's low nibble is group 1's function after the switch (SD Physical
 * Layer 4.3.10). 1: the card is in high-speed mode and takes a clock up to 50 MHz after 8 clocks. */
static int switch_high_speed(void)
{
    u32 words[16], k, st;
    fifo_setup(0);
    REG32(MMC + MMCBLEN) = 64;
    REG32(MMC + MMCNBLK) = 1;
    st = command(6, 0x80FFFFF1u, RSP_48 | CMD_WDATX | CMD_DCLR);
    if (ok(st) && data_ok(st = wait_status(ST0_DRRDY, 100), ST0_DRRDY)) {
        for (k = 0; k < 16; k++) words[k] = REG32(MMC + MMCDRR);
        st = wait_status(ST0_DATDNE, 100);
    }
    REG32(MMC + MMCBLEN) = 512;
    if (!data_ok(st, ST0_DATDNE)) {                  /* the data logic reset; the card stays at default speed */
        u32 ctl = REG32(MMC + MMCCTL);
        REG32(MMC + MMCCTL) = ctl | 1;
        REG32(MMC + MMCCTL) = ctl & ~1u;
        return 0;
    }
    delay_us(10);
    return (((const u8 *)words)[16] & 0xF) == 1;
}

/* The aligned buffer for reads into buffers EDMA can't fill in place (BOUNCE sectors), and for the speed check. */
#define BOUNCE 64u                                   /* 32 KiB: a stream's read (files.c) in one command */
static u32 bounce[BOUNCE * 128] __attribute__((aligned(128)));

#define CHECK 8u                                     /* sectors the start-up checks read */

static u32 bounce_sum(void)
{
    u32 i, sum = 0;
    for (i = 0; i < CHECK * 128; i++) sum = (sum << 1 | sum >> 31) ^ bounce[i];
    return sum;
}

static int read_by(u32 dma, u32 *out, u32 sector, u32 run);
static int dma_ready(void);

/* The card's first sectors read by the CPU at 23 MHz: what the checks below compare with. */
static u32 check_sum;
static int check_read(void)
{
    if (read_by(0, bounce, 0, CHECK)) return 0;
    check_sum = bounce_sum();
    return 1;
}

/* EDMA must bring the same bytes as the CPU did, or it stays off: a transfer out of step would hand over shifted
 * data and report no error. (One that fails, sd_read does again by the CPU and turns EDMA off itself.) */
static void dma_check(void)
{
    if (!dma_ready() || sd_read((u8 *)bounce, 0, CHECK) || !sd_dma) return;
    if (bounce_sum() != check_sum) { sd_dma = 0; sd_dma_fault[0] = 9u << 16 | sd_last_command; }
}

/* At 46.5 MHz, the same again: a CRC error, a time-out or a difference means the board's lines don't carry the faster
 * clock. Short, because it runs at start-up before interrupts are on. */
static int speed_check(void) { return sd_read((u8 *)bounce, 0, CHECK) == 0 && bounce_sum() == check_sum; }

int sd_init(void)
{
    u32 st, ocr, i;
    card_ready = 0;
    last_st = 0;
    rca = 0;                                  /* until CMD3 gives one: a reset card answers CMD55 only for RCA 0. A
                                                 * second sd_init (a remount after USB DRIVE, a new card) once sent the
                                                 * old RCA and got no answer to ACMD41: MOUNT 3 -2 00000010 */
    if (!sd_present()) return fail(-1);
    controller_init();
    delay_us(2000);
    command(0, 0, RSP_NONE | CMD_INITCK);            /* GO_IDLE_STATE, with 80 initialisation clocks */
    delay_us(1000);
    st = command(8, 0x1AA, RSP_48);      /* SEND_IF_COND: 2.7-3.6 V, check pattern */
    high_capacity = 0;
    if (ok(st) && (response() & 0xFFF) == 0x1AA) {
        for (i = 0; i < 2000; i++) {                 /* ACMD41 with HCS until the card leaves busy */
            if (!app_command(41, 0x40FF8000, RSP_48NOCRC)) return fail(-2);
            ocr = response();
            if (ocr & 0x80000000u) { high_capacity = (ocr >> 30) & 1; break; }
            delay_us(1000);
        }
        if (i == 2000) return fail(-3);
    } else {                                         /* SD v1 or MMC: ACMD41 without HCS */
        for (i = 0; i < 2000; i++) {
            if (!app_command(41, 0x00FF8000, RSP_48NOCRC)) return fail(-4);
            if (response() & 0x80000000u) break;
            delay_us(1000);
        }
        if (i == 2000) return fail(-5);
    }
    if (!ok(command(2, 0, RSP_136))) return fail(-6);          /* ALL_SEND_CID */
    if (!ok(command(3, 0, RSP_48))) return fail(-7);           /* SEND_RELATIVE_ADDR */
    rca = response() >> 16;
    sd_sectors = 0;
    if (ok(command(9, rca << 16, RSP_136))) {                  /* SEND_CSD: the size, for USB DRIVE */
        u32 w[4], c_size;
        w[0] = REG32(MMC + MMCRSP01); w[1] = REG32(MMC + MMCRSP23);   /* CSD bits 31-0 ... */
        w[2] = REG32(MMC + MMCRSP45); w[3] = REG32(MMC + MMCRSP67);   /* ... 127-96, as Linux's davinci_mmc reads them */
        for (c_size = 0; c_size < 4; c_size++) sd_csd[c_size] = w[c_size];
        if ((w[3] >> 30) == 1) {                                /* CSD 2.0 (SDHC, SDXC): C_SIZE bits 69-48 */
            c_size = (w[1] >> 16) | ((w[2] & 0x3F) << 16);
            sd_sectors = (c_size + 1) << 10;
        } else if ((w[3] >> 30) == 0) {                         /* CSD 1.0: C_SIZE 73-62, C_SIZE_MULT 49-47, READ_BL_LEN 83-80 */
            u32 mult = (w[1] >> 15) & 7, bl_len = (w[2] >> 16) & 15;
            c_size = (w[1] >> 30) | ((w[2] & 0x3FF) << 2);
            if (bl_len >= 9 && bl_len <= 11) sd_sectors = (c_size + 1) << (mult + 2 + bl_len - 9);
        }
    }
    if (!ok(command(7, rca << 16, RSP_48 | CMD_BSYEXP))) return fail(-8);   /* SELECT_CARD */
    if (app_command(6, 2, RSP_48))                          /* SET_BUS_WIDTH 4 */
        REG32(MMC + MMCCTL) = 4;                                       /* WIDTH0: 4-bit bus */
    if (!ok(command(16, 512, RSP_48))) return fail(-9);         /* SET_BLOCKLEN */
    REG32(MMC + MMCCLK) = 0x100 | 3;                 /* 186 MHz / 8 = 23 MHz for data transfers */
    sd_clock_khz = 23250;
    sd_high_speed = 0;
    card_ready = 1;
    if (!check_read()) return fail(-10);             /* no transfer at all: not a card to mount */
    dma_check();
    if (!high_speed_failed && (REG32(MMC + MMCCTL) & 4) && switch_high_speed()) {
        REG32(MMC + MMCCLK) = 0x100 | 1;             /* 186 MHz / 4 = 46.5 MHz */
        sd_clock_khz = 46500;
        sd_high_speed = 1;
        if (!speed_check()) {                        /* the board can't carry it: the card again, at default speed */
            high_speed_failed = 1;
            return sd_init();
        }
    }
    return 0;
}


void sd_data_clock(u32 clkrt) { REG32(MMC + MMCCLK) = 0x100 | clkrt; }

static void fifo_setup(int write)
{
    REG32(MMC + MMCFIFOCTL) = 1;                     /* reset */
    REG32(MMC + MMCFIFOCTL) = 0;
    REG32(MMC + MMCFIFOCTL) = 4 | (write ? 2 : 0);   /* 64-byte level, direction, 4-byte access */
}

/* Up to SD_RUN sectors go in one command: CMD18 or CMD25 for more than one, ended by STOP_TRANSMISSION (CMD12),
 * which saves the card's per-command overhead (for writes, a programming wait per sector: about 3 ms on a unit's
 * card, so 170 KiB/s one sector at a time). */
#define SD_RUN 128u

static int stop(void) { return ok(command(12, 0, RSP_48 | CMD_BSYEXP)); }

static int read_fail(int code, u32 st, u32 run)   /* the data logic reset, and a multi-block read stopped */
{
    u32 ctl = REG32(MMC + MMCCTL);
    REG32(MMC + MMCCTL) = ctl | 1;
    REG32(MMC + MMCCTL) = ctl & ~1u;
    if (run > 1) stop();
    return io_fail(code, st);
}

static int dma_ready(void)
{
    if (!sd_dma) return 0;
    if (!dma_owned) {
        if (psc_enable(PSC0, PSC0_EDMA_CC) < 0 || psc_enable(PSC0, PSC0_EDMA_TC0) < 0) { sd_dma = 0; return 0; }
        REG32(EDMA_DRAE1) |= (1u << CH_RX) | (1u << CH_TX);
        dma_owned = 1;
    }
    return 1;
}

static void dma_disarm(u32 ch)
{
    u32 bit = 1u << ch;
    REG32(EDMA_S1_EECR) = bit;
    REG32(EDMA_S1_ECR) = bit;                  /* an event the channel didn't take (a CPU read's) */
    REG32(EDMA_S1_SECR) = bit;
    REG32(EDMA_EMCR) = bit;
    REG32(EDMA_S1_ICR) = bit;
}

/* PaRAM set `ch` for `sectors` sectors: 64 bytes (ACNT 4, BCNT 16) at each event, CCNT 8 a sector. */
static void dma_arm(u32 ch, u32 src, u32 dst, u32 src_bidx, u32 dst_bidx, u32 sectors)
{
    dma_disarm(ch);
    REG32(PARAM(ch) + 0x00) = 0x00100004u | (ch << 12);   /* TCINTEN, TCC ch, AB-synchronised */
    REG32(PARAM(ch) + 0x04) = src;
    REG32(PARAM(ch) + 0x08) = 16u << 16 | 4u;
    REG32(PARAM(ch) + 0x0C) = dst;
    REG32(PARAM(ch) + 0x10) = dst_bidx << 16 | src_bidx;
    REG32(PARAM(ch) + 0x14) = 0xFFFFu;                    /* no link */
    REG32(PARAM(ch) + 0x18) = (dst_bidx * 16u) << 16 | src_bidx * 16u;
    REG32(PARAM(ch) + 0x1C) = sectors * 8u;
    REG32(EDMA_S1_EESR) = 1u << ch;
}

static int dma_finished(u32 ch)                /* its last transfer done (DATDNE has come): within 10 ms */
{
    u32 start = timer_ticks();
    while (!(REG32(EDMA_S1_IPR) & (1u << ch)))
        if (timer_ticks() - start > 10u * TICKS_PER_MS) return 0;
    return 1;
}

static void dma_failed(u32 ch, int code, u32 st)      /* the registers as the transfer left them, then the channel off */
{
    sd_dma_fault[0] = (u32)-code << 16 | sd_last_command;
    sd_dma_fault[1] = st;
    sd_dma_fault[2] = REG32(MMC + MMCST1);
    sd_dma_fault[3] = REG32(EDMA_S1_ER);
    sd_dma_fault[4] = REG32(EDMA_S1_EER);
    sd_dma_fault[5] = REG32(EDMA_EMR);
    sd_dma_fault[6] = REG32(EDMA_S1_SER);
    sd_dma_fault[7] = REG32(PARAM(ch) + 0x1C);
    sd_dma_fault[8] = REG32(PARAM(ch) + (ch == CH_RX ? 0x0C : 0x04));
    dma_disarm(ch);
}

/* Whether channel `ch` has made its first transfer of `bursts`, within WRITE_START_MS. */
static int dma_started(u32 ch, u32 bursts)
{
    u32 start = timer_ticks();
    while (REG32(PARAM(ch) + 0x1C) == bursts)
        if (timer_ticks() - start > WRITE_START_MS * TICKS_PER_MS) return 0;
    return 1;
}

/* Whether a transfer that failed with `st` may be EDMA's doing: no error on the bus reported (a wait of ours that ran
 * out sets TOUTRS, so that one says nothing). */
static int dma_suspect(u32 st) { return !(st & (ST0_TOUTRD | ST0_CRCWR | ST0_CRCRD | ST0_CRCRS)); }

static int read_by(u32 dma, u32 *out, u32 sector, u32 run)   /* one command's sectors, by EDMA or the CPU */
{
    u32 i, st;
    fifo_setup(0);
    REG32(MMC + MMCBLEN) = 512;
    REG32(MMC + MMCNBLK) = run;
    if (dma) {
        cache_inv(out, run * 512);                 /* whole lines of its own: nothing of the caller's is lost */
        dma_arm(CH_RX, MMC + MMCDRR, (u32)out, 0, 4, run);
    }
    st = command(run > 1 ? 18 : 17, high_capacity ? sector : sector * 512,
                 RSP_48 | CMD_WDATX | CMD_DCLR | (dma ? CMD_DMATRIG : 0));
    if (!ok(st)) { if (dma) dma_failed(CH_RX, -2, st); return read_fail(-2, st, 1); }
    if (!dma) {
        sd_cpu_moving = 1;
        for (i = 0; i < run * 512 / 4; i += 16) {    /* 64-byte FIFO fills */
            u32 k;
            if (!data_ok(st = wait_status(ST0_DRRDY, 500), ST0_DRRDY)) { sd_cpu_moving = 0; return read_fail(-3, st, run); }
            for (k = 0; k < 16; k++) *out++ = REG32(MMC + MMCDRR);
        }
        sd_cpu_moving = 0;
    }
    if (!data_ok(st = wait_status(ST0_DATDNE, 500), ST0_DATDNE)) { if (dma) dma_failed(CH_RX, -4, st); return read_fail(-4, st, run); }
    if (dma) {
        if (!dma_finished(CH_RX)) { dma_failed(CH_RX, -8, st); return read_fail(-8, st, run); }
        dma_disarm(CH_RX);
        cache_inv(out, run * 512);                 /* in case anything read a line of it meanwhile */
        sd_dma_reads += run;
    }
    if (run > 1 && !stop()) return io_fail(-7, last_st);
    return 0;
}

static int read_run(u32 *out, u32 sector, u32 run)
{
    int r, slow = high_speed_failed;
    if (!dma_ready() || ((u32)out & (LINE - 1))) return read_by(0, out, sector, run);
    r = read_by(1, out, sector, run);
    if (r == 0 || r == -7 || !dma_suspect(sd_io_status) || read_by(0, out, sector, run)) return r;
    sd_dma = 0;                                /* the CPU could: the card and its clock are fine */
    high_speed_failed = slow;
    return 0;
}

int sd_read(u8 *buffer, u32 sector, u32 count)
{
    if (!card_ready || ((u32)buffer & 3)) return -1;
    while (count) {
        u32 run = count > SD_RUN ? SD_RUN : count;
        int r;
        if (run > 1 && dma_ready() && ((u32)buffer & (LINE - 1))) {   /* EDMA into the aligned buffer, then copied */
            u32 i, *to = (u32 *)buffer;
            if (run > BOUNCE) run = BOUNCE;
            if ((r = read_run(bounce, sector, run)) != 0) return r;
            for (i = 0; i < run * 128; i++) to[i] = bounce[i];
        } else if ((r = read_run((u32 *)buffer, sector, run)) != 0) return r;
        sd_reads += run;
        buffer += run * 512;
        sector += run;
        count -= run;
    }
    return 0;
}

/* By EDMA, a write is the original firmware's: the FIFO reset, the PaRAM set armed, then the command with DCLR and
 * DMATRIG, which has the EDMA fill the FIFO at once. Without EDMA, a write as Linux's davinci_mmc does it: 64 bytes in the FIFO before the command, which goes without DCLR,
 * then 64 bytes at each DXRDY. Unit session 2 found this out the hard way: the controller holds a write command
 * until its FIFO has data (so the command first, as with EDMA, is never answered), and DCLR after the FIFO is primed
 * leaves the controller dropping out of the transfer short of DATDNE; either way the card then stays silent until
 * it is taken out. (Waiting for MMCST1 FIFOEMP instead of DXRDY also works on a unit.) */
static int write_run(u32 dma, const u32 *in, u32 sector, u32 run)   /* one command's sectors, by EDMA or the CPU */
{
    u32 i, k, st, taken = 0, programming, begin = timer_ticks();
    fifo_setup(1);
    REG32(MMC + MMCBLEN) = 512;
    REG32(MMC + MMCNBLK) = run;
    if (dma) {                                   /* EDMA reads DDR: the caches' copy goes there first */
        cache_wbinv((void *)in, run * 512);
        dma_arm(CH_TX, (u32)in, MMC + MMCDXR, 4, 0, run);
        st = command_within(run > 1 ? 25 : 24, high_capacity ? sector : sector * 512,
                            RSP_48 | CMD_WDATX | CMD_DTRW | CMD_DCLR | CMD_DMATRIG, WRITE_START_MS);
        if (!(status & ST0_ERRORS) && !dma_started(CH_TX, run * 8)) {    /* answered or not: the CPU takes it over */
            dma_failed(CH_TX, -2, st);
            sd_dma = 0;
            dma = 0;
            taken = 1;
        } else if (!ok(st)) { dma_failed(CH_TX, -2, st); return write_fail(-2, st); }
    }
    if (!dma) {
        if (taken) {                             /* room for the first 64 bytes: DXRDY counts from after them */
            status |= REG32(MMC + MMCST0);
            status &= ~ST0_DXRDY;
        }
        for (k = 0; k < 16; k++) REG32(MMC + MMCDXR) = *in++;
        if (!taken)
            st = command(run > 1 ? 25 : 24, high_capacity ? sector : sector * 512, RSP_48 | CMD_WDATX | CMD_DTRW);
        else if (!(st & ST0_RSPDNE))
            st = last_st = wait_status(ST0_RSPDNE, 500);
        if (!ok(st)) return write_fail(-2, st);
        sd_cpu_moving = 1;
        for (i = 16; i < run * 512 / 4; i += 16) {
            if (!data_ok(st = wait_status(ST0_DXRDY, 500), ST0_DXRDY)) {
                sd_cpu_moving = 0;
                if (run > 1) stop();
                return write_fail(-3, st);
            }
            for (k = 0; k < 16; k++) REG32(MMC + MMCDXR) = *in++;
        }
        sd_cpu_moving = 0;
    }
    /* DATDNE waits for the card's CRC status and its programming (busy); the SD limit for that is 250 ms (SDSC)
     * to 500 ms (SDHC/SDXC) a block, and 2 s leaves room. */
    if (!data_ok(st = wait_status(ST0_DATDNE, 2000), ST0_DATDNE)) {
        if (dma) dma_failed(CH_TX, -4, st);
        if (run > 1) stop();
        return write_fail(-4, st);
    }
    if (dma) {
        if (!dma_finished(CH_TX)) { dma_failed(CH_TX, -8, st); if (run > 1) stop(); return write_fail(-8, st); }
        dma_disarm(CH_TX);
        sd_dma_writes += run;
    }
    if (run > 1 && !stop()) return write_fail(-7, last_st);
    programming = timer_ticks();                 /* CMD13 until the card is back in tran (state 4) */
    for (;;) {
        if (!ok(st = command(13, rca << 16, RSP_48))) return write_fail(-5, st);
        if ((response() & 0x1E00) == 0x800) break;
        if (timer_ticks() - programming > 1000u * TICKS_PER_MS) return write_fail(-6, response());
    }
    if (timer_ticks() - begin > sd_write_slowest) sd_write_slowest = timer_ticks() - begin;
    return 0;
}

int sd_write(const u8 *buffer, u32 sector, u32 count)
{
    if (!card_ready || ((u32)buffer & 3)) return -1;
    while (count) {
        u32 run = count > SD_RUN ? SD_RUN : count;
        int r, slow = high_speed_failed, dma = sd_dma_reads && dma_ready();
        r = write_run((u32)dma, (const u32 *)buffer, sector, run);
        if (r && dma && (r == -4 || r == -8) && dma_suspect(sd_io_status)
            && write_run(0, (const u32 *)buffer, sector, run) == 0) {
            sd_dma = 0;                        /* as read_run */
            high_speed_failed = slow;
            r = 0;
        }
        if (r) return r;
        sd_writes += run;
        buffer += run * 512;
        sector += run;
        count -= run;
    }
    return 0;
}
