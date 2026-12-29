#include "kernel.h"
#include "tusb.h"
#include "usb_c6748.h"

/* The debug port: a second USB MIDI cable ("Enaga Debug") on the MIDI endpoints, for getting Enaga's log, its
 * state and the screen out of a unit without photographing the STATUS page. tools/usb_debug.py is the computer's
 * end. Cable 0 stays the app's MIDI port, untouched: the debug port sends only when cable 0 has nothing waiting,
 * and only after the computer has asked for something, so a computer that never opens the port never gets its
 * traffic. It never fills more than DEBUG_SHARE bytes of TinyUSB's MIDI IN buffer, so MIDI waits behind at
 * most that much debug data (two packets) and the two packets the FIFO holds: about 0.3 ms at full speed, less at high.
 *
 * Every message is SysEx with the non-commercial ID: F0 7D 45 <command> <data> F7 (45 is 'E'). Data bytes are
 * 7-bit: text as it is (log lines are ASCII; anything above 7F goes as '?'), numbers as groups of 7 bits, lowest
 * first (a 32-bit word in 5 bytes).
 *
 *   From the computer                         The unit's answer
 *   00 HELLO                                  00 "ENAGA <version> <protocol version>"
 *   01 LOG ON                                 01 <sequence: 3 bytes> <text>, for each line kept (LOG_LINES) and
 *                                                then each new one as it is logged; 02 <count: 3 bytes> when
 *                                                lines were overwritten before they could be sent
 *   02 LOG OFF                                -
 *   03 STATUS                                 03 <text>, a "NAME VALUE" line per item, then 03 alone (the end)
 *   04 SCREEN                                 04 <row> <128 pixels, 0-15>, for rows 0-127, of the frame shown last
 *   05 PEEK <address: 5 bytes> <words: 1>     05 <address: 5 bytes> <word: 5 bytes> ..., 1-32 words read from
 *                                                RAM (DDR, shared RAM, L2) or the USB0 wrapper's and SYSCFG0's
 *                                                registers; 7F <command> "<reason>" if not allowed
 *   06 KEY <key> <1 down, 0 up>               06, once a frame has been drawn after it (see below)
 *   07 TURN <encoder 0-4> <detents: 2>        07, likewise; detents are 14-bit two's complement
 *   08 PAD <pad 0-14> <velocity>              08, likewise; velocity 1-127 presses, 0 releases
 *   09 PRESSURE <pad> <0-127>                 09, likewise; the pad must be held from here
 *   0A RELEASE                                0A, likewise: every key and pad held from here let go
 *   0B APP_BEGIN <size: 5> enc(header)        0B: an app package (APP.ENA) of `size` bytes follows. The running
 *                                                app stops; the header is checked against the app window
 *   0C APP_DATA <offset: 5> enc(bytes)        0C <next offset: 5>: the package from `offset` on, in order, up to
 *                                                APP_CHUNK bytes a message
 *   0D APP_END <flags> [folder]               0D once the CRC is right: flags bit 0 installs it as
 *                                                /ENAGA/APPS/<folder>/APP.ENA, bit 1 starts it (from the card when
 *                                                installed, else from RAM; it starts on the next main-loop pass, so
 *                                                watch STATUS APP / APP_STATUS for the outcome)
 *   Each of these answers 7F <command> "<reason>" when refused (the loader's words: APP CRC ERROR, ...).
 *   0E PROFILE <op> [<interval us: 2>]        0E <running> <samples: 5> <buffer address: 5> <capacity: 3>
 *                                                <interval us: 3>: op 1 starts the PC sampler (profile.c) afresh,
 *                                                every interval (50-16383 us, 1013 if not given), 0 stops it, 2
 *                                                only asks; the samples (interrupted addresses) are read with PEEK
 *   0F FILE_INFO <path>                       0F <1 there, 0 not> <size: 5>: a file under /ENAGA/DATA/<folder>/
 *   10 FILE_BEGIN <size: 5> <crc: 5> <path>   10: a file of `size` bytes and that CRC-32 follows, for <path> (under
 *                                                /ENAGA/DATA/<folder>/ only); the running app stops first
 *   11 FILE_DATA <offset: 5> enc(bytes)       11 <next offset: 5>: its bytes, in order, up to 256 at a time
 *   12 FILE_END                               12 once its size and CRC are right and it has its real name
 *                                                (card_files.c); refusals: BAD PATH, NO CARD, WRITE FAILED, ...
 *   13 APPS                                   13 "<crc> <folder>/<name>" for each app installed (the first
 *                                                APPS_LISTED), crc the package header's (8 hex digits; "-" if the
 *                                                folder holds no package), then 13 alone (the end); refused NO
 *                                                CARD. For the Apps page's update notices
 *   14 SCREEN_CHANGED <screen, 0-127>         14 <row> <128 pixels, 0-15> for each row that differs from that screen,
 *                                                then 14 <screen>: the number of this one, for the next request.
 *                                                Every row if it isn't the last one sent (0 never is)
 *   15 INPUT                                  15 <keys: 7> <pads: 3> <knobs: 5 x 2>: what is held on the unit itself,
 *                                                not from here: keys as bits 0-47 (enaga_key) and 48 (POWER), pads
 *                                                as bits 0-14, each knob's count of detents (A, B, C, D, VALUE; its
 *                                                low 14 bits, wrapping), all as groups of 7 bits, lowest first
 *   enc(): 8-bit data as 7-bit bytes, a group of 7 bytes at a time: first a byte of their top bits (bit i for
 *   byte i), then their low 7 bits.
 *   anything else                             7F <command> "UNKNOWN"
 *
 * Remote input (06-0A) goes through main.c's remote_*: keys and pads as if pressed on the unit, keys 0-47 as
 * enaga_key and 48 for POWER, which is refused ("NOT ALLOWED") unless F1 is down, as it would switch the unit off.
 * The answer waits until the input has been delivered and a frame drawn after it, so a SCREEN asked for next
 * shows its effect. Remote input is let go when the computer releases it, stops reading (below), or USB goes,
 * when anything on the unit is pressed or turned, and after REMOTE_HOLD_MS without any request: a program killed
 * while holding a key never says so, and Windows goes on reading the port (unit session, 2026-11-25), so a
 * script holding longer sends something meanwhile (usb_debug.py's Client.wait sends HELLO each second).
 *
 * One request is answered at a time: a new one (up to four wait) waits for the message being sent to finish,
 * then replaces the rest of the answer under way. If nothing can be sent for DEBUG_STALL_MS (the computer stopped reading), the log stops and the answer
 * is dropped (the message under way still ends whole), so a forgotten port does not hold up the app's MIDI for
 * long. */

#define DEBUG_PROTOCOL  11                   /* 3 and 5 had diagnostics as 0B (IN_MODE, ISOUPDATE), since removed;
                                                * 7: the APP commands; 8: PROFILE and the FILE commands; 9: APPS; 10: SCREEN_CHANGED; 11: INPUT */
#define DEBUG_CABLE     1
#define DEBUG_STALL_MS  2000u
#define REMOTE_HOLD_MS  5000u                  /* remote input let go after this long without a request */
/* Bytes of TinyUSB's MIDI IN buffer the debug port may fill: two packets. A pass of the main loop fills it once, and
 * under a heavy app there is about one a block, so this sets how fast a screen goes out then. */
#define DEBUG_SHARE     (usb_speed_high() ? 1024u : 128u)
#define PACKETS_MAX     32u                    /* handed to TinyUSB at a time: one by one, a screen costs 9 ms more */
#define REQUEST_MAX     320                    /* an APP_DATA of APP_CHUNK bytes, encoded */
#define APP_CHUNK       256u
#define MESSAGE_MAX     (8 + 5 + 5 * PEEK_MAX + 2)   /* the longest: a full PEEK (a screen row is 8 + 128 + 2) */
#define PEEK_MAX        32u

enum { HELLO, LOG_ON, LOG_OFF, STATUS, SCREEN, PEEK, KEY, TURN, PAD, PRESSURE, RELEASE, APP_BEGIN, APP_DATA, APP_END,
       PROFILE, FILE_INFO, FILE_BEGIN, FILE_DATA, FILE_END, APPS, SCREEN_CHANGED, INPUT, LOST = 2,
       ERROR = 0x7F };

u32 usb_debug_requests, usb_debug_messages;    /* counted for tests and STATUS */

static u8 request[REQUEST_MAX];                /* the SysEx being received, from its command byte */
static u32 request_bytes;
static int receiving;
#define PENDING_MAX     4                      /* requests received, waiting for the current message to finish */
static u8 pending[PENDING_MAX][REQUEST_MAX];
static u32 pending_bytes[PENDING_MAX];
static u32 pending_head;
static int has_pending;                        /* how many wait */

static u8 message[MESSAGE_MAX];                /* the message being sent */
static u32 message_bytes, message_sent;

static int log_on;
static u32 log_next;                           /* the next log line to send: an index into log_count's count */
static int answering = -1;                     /* the request being answered, or -1 */
static u32 answer_step;                        /* how far: the status line or screen row */
static u8 screen[CANVAS_W * CANVAS_H] __attribute__((aligned(4)));   /* the frame being sent, copied when asked for */
static u8 row_changed[CANVAS_H];               /* SCREEN_CHANGED's answer: the rows to send */
static u32 screen_number;                      /* which screen `screen` is, 1-127, for SCREEN_CHANGED; 0: none of its */
static u32 peek_address, peek_words;
static u32 app_next;                           /* APP_DATA's answer: the offset it expects next */
static int file_there;                         /* FILE_INFO's answer */
static u32 file_size;
#define APPS_LISTED     48
static char apps_listed[APPS_LISTED][APPS_FOLDER];   /* APPS's answer: the folders, read at the request */
static int apps_count;

/* enc() undone: groups of a top-bits byte and up to 7 low-7-bit bytes; returns the bytes made (at most max) */
static u32 unpack8(const u8 *in, u32 n, u8 *out, u32 max)
{
    u32 made = 0;
    while (n) {
        u8 top = *in++;
        u32 i;
        n--;
        for (i = 0; i < 7 && n && made < max; i++, n--) out[made++] = (u8)(*in++ | ((top >> i) & 1u) << 7);
    }
    return made;
}
static u32 progress_ms;                        /* when something was last sent */
static u32 input_pass;                         /* kernel_passes when the remote input being answered was given */
static u32 request_ms;                         /* when the last request came */

/* ---- Building messages ---- */

static void begin(int command)
{
    message[0] = 0xF0; message[1] = 0x7D; message[2] = 0x45; message[3] = (u8)command;
    message_bytes = 4;
    message_sent = 0;
}

static void add(u8 byte) { if (message_bytes < MESSAGE_MAX - 1) message[message_bytes++] = (u8)(byte & 0x7F); }

static void add_number(u32 value, int bytes) { while (bytes--) { add((u8)(value & 0x7F)); value >>= 7; } }

static void add_text(const char *s) { while (*s) { add((u8)(*s & 0x80 ? '?' : *s)); s++; } }

static void add_dec(u32 value)
{
    char digits[11];
    int n = 0;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (n) add((u8)digits[--n]);
}

static void add_signed(int value)
{
    if (value < 0) { add('-'); add_dec((u32)-value); } else add_dec((u32)value);
}

static void add_hex(u32 value)
{
    int shift;
    for (shift = 28; shift >= 0; shift -= 4) add((u8)"0123456789ABCDEF"[(value >> shift) & 15]);
}

static void finish(void) { message[message_bytes++] = 0xF7; usb_debug_messages++; }

static void error(int command, const char *reason)
{
    begin(ERROR);
    add((u8)command);
    add_text(reason);
    finish();
}

/* ---- Sending: the message as USB MIDI event packets on the debug cable, as many as TinyUSB takes ---- */

static int send_some(void)                     /* 1 when the whole message has gone */
{
    u32 kept = CFG_TUD_MIDI_TX_BUFSIZE - DEBUG_SHARE;
    while (message_sent < message_bytes) {
        u8 packets[4 * PACKETS_MAX];
        u32 free = tud_midi_n_write_available(0), room, count = 0, from = message_sent, i;
        /* Leave the rest of the buffer to MIDI: what cable 0 sends waits behind at most DEBUG_SHARE bytes of ours,
         * even during a screen. */
        if (free < kept + 4) return 0;
        room = (free - kept) / 4;
        if (room > PACKETS_MAX) room = PACKETS_MAX;
        for (; count < room && from < message_bytes; count++) {
            u32 left = message_bytes - from, n = left > 3 ? 3 : left;
            u8 *packet = packets + 4 * count;
            /* CIN 4: SysEx starts or continues (3 bytes); 5, 6, 7: it ends with 1, 2 or 3 bytes. Only the last byte
             * is F7: data bytes are 7-bit. */
            packet[0] = (u8)(DEBUG_CABLE << 4 | (message[from + n - 1] == 0xF7 ? 4 + n : 4));
            for (i = 0; i < 3; i++) packet[1 + i] = i < n ? message[from + i] : 0;
            from += n;
        }
        if (tud_midi_packet_write_n(packets, count) != count) return 0;
        message_sent = from;
        progress_ms = timer_ms();
    }
    return 1;
}

/* ---- The answers ---- */

/* The STATUS answer's lines, one per step; 0 past the last. */
static int status_line(u32 step)
{
    begin(STATUS);
    switch (step) {
    case 0: add_text("VERSION " ENAGA_VERSION); break;
    case 1: add_text("BUILD " ENAGA_BUILD); break;
    case 2: add_text("UPTIME_MS "); add_dec(timer_ms()); break;
    case 3: add_text("APP "); add_text(app_name[0] ? app_name : "-"); break;
    case 4: add_text("APP_STATUS "); add_text(app_status); break;
    case 5: add_text("CRASH "); add_text(crash_reason[0] ? crash_reason : "-"); break;
    case 6: add_text("CRASH_PC "); add_hex(crash_pc); add_text(" EFR "); add_hex(crash_efr); add_text(" IERR ");
            add_hex(crash_ierr); break;
    case 7: add_text("AUDIO "); add_signed(audio_status); add_text(" BLOCKS "); add_dec(audio_blocks);
            add_text(" OVERRUNS "); add_dec(audio_overruns); break;
    case 8: add_text("AUDIO_LOAD_PEAK "); add_dec(audio_cycles_peak / (AUDIO_BUDGET_CYCLES / 1000u)); break;
    case 9: add_text("USB_AUDIO_OUT "); add_dec(usb_audio_out_packets); add_text(" OVERRUNS ");
            add_dec(usb_audio_out_overruns); add_text(" UNDERRUNS "); add_dec(usb_audio_out_underruns); break;
    case 10: add_text("USB_AUDIO_IN "); add_dec(usb_audio_in_packets); add_text(" LATE "); add_dec(usb_audio_in_late);
            add_text(" UNDERRUNS "); add_dec(usb_audio_in_underruns); break;
    case 11: add_text("USB_DRIVE READ "); add_dec(usb_drive_read_sectors); add_text(" WRITTEN ");
             add_dec(usb_drive_written_sectors); add_text(" ERRORS "); add_dec(usb_drive_errors); break;
    case 12: add_text("USB_MIDI_LOST "); add_dec(usb_tx_lost); break;
    /* Where USB DRIVE's time went since the page opened (usb.c): per direction the callbacks, the ms in the SD
     * driver, and the ms between callbacks; then the drive's packets and the ms the host took to take or send
     * them (musb_enaga.h). */
    case 17: add_text("USB_DRIVE_TIME R "); add_dec(usb_drive_calls[0]); add_text(" SD_MS ");
             add_dec(usb_drive_sd_us[0] / 1000u); add_text(" GAP_MS "); add_dec(usb_drive_gap_us[0] / 1000u);
             add_text(" W "); add_dec(usb_drive_calls[1]); add_text(" SD_MS "); add_dec(usb_drive_sd_us[1] / 1000u);
             add_text(" GAP_MS "); add_dec(usb_drive_gap_us[1] / 1000u); add_text(" AHEAD ");
             add_dec(usb_drive_ahead[0]); add_text(" BEHIND "); add_dec(usb_drive_ahead[1]); break;
    case 18: add_text("USB_DRIVE_PACKETS IN "); add_dec(enaga_musb_in_packets[2]); add_text(" WAIT_MS ");
             add_dec(enaga_musb_in_wait_us[2] / 1000u); add_text(" OUT "); add_dec(enaga_musb_out_packets[2]);
             add_text(" GAP_MS "); add_dec(enaga_musb_out_gap_us[2] / 1000u); break;
    case 13: add_text("MIDI IN "); add_dec(midi_messages_in); add_text(" OUT "); add_dec(midi_messages_out);
             add_text(" DROPPED "); add_dec(midi_dropped_out); break;
    case 14: add_text("SD READ "); add_dec(sd_reads); add_text(" WRITTEN "); add_dec(sd_writes); add_text(" ERROR ");
             add_signed(sd_io_error); add_text(" COMMAND "); add_dec(sd_io_command); add_text(" STATUS ");
             add_hex(sd_io_status); break;
    case 15: add_text("BATTERY "); add_signed(battery_level()); break;
    case 16: add_text("LOG_COUNT "); add_dec(log_count); break;
    case 19: add_text("USB_DRIVE_FIFO IN_EMPTY "); add_dec(enaga_musb_in_empty[2]); add_text(" IN_QUEUED ");
             add_dec(enaga_musb_in_queued[2]); add_text(" OUT_BACKLOG "); add_dec(enaga_musb_out_backlog[2]);
             add_text(" OUT_ALONE "); add_dec(enaga_musb_out_alone[2]); break;
    case 20: add_text("USB_ISR "); add_dec(usb_isr_count); add_text(" US "); add_dec(usb_isr_us); add_text(" MAX_US ");
             add_dec(usb_isr_max_us); break;
    case 21: add_text("USB_SPEED "); add_text(!usb_configured() ? "-" : usb_speed_high() ? "HIGH" : "FULL"); break;
    case 22: add_text("USB_AUDIO_COST WRITE "); add_dec(usb_audio_write_cycles); add_text(" PEAK ");
             add_dec(usb_audio_write_peak); add_text(" LOAD "); add_dec(usb_audio_load_cycles); add_text(" PEAK ");
             add_dec(usb_audio_load_peak); break;
    case 23: add_text("BACKSTOP "); add_text(backstop_running ? "ON" : "OFF"); add_text(" KICKS ");
             add_dec(backstop_kicks); break;
    case 24: add_text("AUDIO_LOAD_AVERAGE "); add_dec((audio_cycles_smooth >> 8) / (AUDIO_BUDGET_CYCLES / 1000u)); break;
    case 25: add_text("USB_AUDIO_IN_DEBUG SKIPPED "); add_dec(usb_audio_in_skipped); add_text(" STARVED ");
             add_dec(usb_audio_in_starved); add_text(" GAP_US "); add_dec(usb_audio_write_gap_us); add_text(" LAST ");
             for (u32 k = 0; k < 5; k++) { add_dec(usb_audio_starved_at[k]); if (k < 4) add_text(" "); }
             break;
    case 26: add_text("USB_AUDIO_IN_SIZES");
             for (u32 k = 0; k < 2; k++) {
                 add_text(k ? " MULTI " : " MAIN ");
                 for (u32 j = 0; j < 3; j++) { add_dec(usb_audio_in_sizes[k][j]); add_text(" "); }
                 add_text("RUNS "); add_dec(usb_audio_in_long_runs[k]); add_text(" MAX "); add_dec(usb_audio_in_long_max[k]);
                 add_text(" MISSED "); add_dec(usb_audio_in_missed[k]);
             }
             break;
    case 27: add_text("SD_BUS KHZ "); add_dec(sd_clock_khz); add_text(" HIGH_SPEED "); add_dec((u32)sd_high_speed);
             add_text(" DMA "); add_dec((u32)sd_dma); add_text(" DMA_READ "); add_dec(sd_dma_reads);
             add_text(" DMA_WRITTEN "); add_dec(sd_dma_writes);
             break;
    case 28: add_text("SD_DMA_FAULT");
             for (u32 k = 0; k < 9; k++) { add_text(" "); add_hex(sd_dma_fault[k]); }
             break;
    case 29: add_text("AUDIO_RESTARTS "); add_dec(audio_restarts); break;
    case 30: add_text("CARD_PAUSES "); add_dec(card_pauses); break;   /* card.c: rounds that gave way to the main loop */
    case 31: {                                 /* files.c: files_space, and its last count after a mount */
        uint32_t free = 0, total = 0;
        int32_t r = files_space(&free, &total);
        add_text("CARD_SPACE "); add_text(r < 0 ? "-" : ""); add_dec((u32)(r < 0 ? -r : r));
        add_text(" FREE_KIB "); add_dec(free); add_text(" TOTAL_KIB "); add_dec(total);
        add_text(" COUNT_MS "); add_dec(space_count_ms); add_text(" COUNTS "); add_dec(space_counts);
        break;
    }
    case 32: add_text("CARD_MAP "); add_dec(map_count);   /* files.c: fast seek's cluster maps made */
             add_text(" US "); add_dec(map_us); add_text(" MAX_US "); add_dec(map_max_us);
             break;
    case 33: {                                 /* where the card's time goes, in us since start-up (each wraps at 2^32) */
        const u64 per_us = TICKS_PER_MS / 1000u;
        add_text("CARD_TIME RUN_US "); add_dec((u32)(card_run_ticks / per_us));
        add_text(" WAIT_US "); add_dec((u32)(sd_wait_ticks / per_us));
        add_text(" PAUSED_US "); add_dec((u32)(card_paused_ticks / per_us));
        add_text(" AWAY_US "); add_dec((u32)(card_away_ticks / per_us));
        break;
    }
    case 34: break;                            /* the end: the command alone */
    default: return 0;
    }
    finish();
    return 1;
}

/* Takes the canvas into `screen`, and marks the rows that differ from the screen numbered `since` (all, if the last
 * one sent wasn't that). */
static void screen_changes(u32 since)
{
    u32 row, x, all = !since || since != screen_number;
    for (row = 0; row < CANVAS_H; row++) {
        const u32 *now = (const u32 *)(const void *)(canvas + row * CANVAS_W);
        u32 *was = (u32 *)(void *)(screen + row * CANVAS_W), differs = all;
        for (x = 0; x < CANVAS_W / 4; x++) { differs |= now[x] ^ was[x]; was[x] = now[x]; }
        row_changed[row] = differs != 0;
    }
    screen_number = screen_number % 127 + 1;
}

static int screen_row(int command, u32 row)
{
    u32 x;
    if (row >= CANVAS_H) return 0;
    begin(command);
    add((u8)row);
    for (x = 0; x < CANVAS_W; x++) add(screen[row * CANVAS_W + x]);
    finish();
    return 1;
}

static int peek_allowed(u32 address, u32 words)
{
    u32 end = address + 4u * words;
    if (address & 3 || !words || words > PEEK_MAX || end < address) return 0;
    return (address >= 0xC0000000u && end <= 0xC8000000u)      /* DDR */
        || (address >= 0x80000000u && end <= 0x80020000u)      /* shared RAM */
        || (address >= 0x11800000u && end <= 0x11840000u)      /* L2 */
        || (address >= 0x01E00000u && end <= 0x01E00400u)      /* the USB0 wrapper (not the core: reads clear) */
        || (address >= 0x01C14000u && end <= 0x01C14200u);     /* SYSCFG0 */
}

static void peek_message(void)
{
    u32 i;
    begin(PEEK);
    add_number(peek_address, 5);
    for (i = 0; i < peek_words; i++) add_number(REG32(peek_address + 4u * i), 5);
    finish();
}

/* The next message of the answer under way into `message`; 0 when it is done, -1 while it waits for a frame. */
static int next_answer(void)
{
    switch (answering) {
    case KEY: case TURN: case PAD: case PRESSURE: case RELEASE:
        if (answer_step) return 0;
        /* Keys reach the app at the next pass's poll_inputs, pads at once: a frame drawn in a later pass than the
         * request's comes after either. */
        if ((int)(kernel_drawn - input_pass) <= 0) return -1;
        answer_step = 1;
        begin(answering);
        finish();
        return 1;
    case STATUS: return status_line(answer_step++);
    case SCREEN: return screen_row(SCREEN, answer_step++);
    case SCREEN_CHANGED:
        while (answer_step < CANVAS_H && !row_changed[answer_step]) answer_step++;
        if (answer_step < CANVAS_H) return screen_row(SCREEN_CHANGED, answer_step++);
        if (answer_step++ > CANVAS_H) return 0;
        begin(SCREEN_CHANGED);
        add((u8)screen_number);
        finish();
        return 1;
    case PEEK: if (answer_step++) return 0; peek_message(); return 1;
    case APPS: {
        u32 crc = 0;
        int i;
        char title[ENAGA_NAME_BYTES];
        if ((int)answer_step > apps_count) return 0;
        begin(APPS);
        if ((int)answer_step < apps_count) {   /* one app a message; a message alone ends the list */
            const char *folder = apps_listed[answer_step];
            if (apps_package(folder, &crc, title) == 0) {
                for (i = 7; i >= 0; i--) add((u8)"0123456789abcdef"[(crc >> (4 * i)) & 15]);
            } else {
                add('-');
                title[0] = 0;
            }
            add(' ');
            add_text(folder);
            add('/');
            add_text(title);
        }
        answer_step++;
        finish();
        return 1;
    }
    case FILE_INFO: case FILE_BEGIN: case FILE_DATA: case FILE_END:
        if (answer_step++) return 0;
        begin(answering);
        if (answering == FILE_INFO) { add((u8)file_there); add_number(file_size, 5); }
        if (answering == FILE_DATA) add_number(card_file_next(), 5);
        finish();
        return 1;
    case INPUT: {
        u64 keys = unit_keys_held();
        int i;
        if (answer_step++) return 0;
        begin(INPUT);
        add_number((u32)keys, 4);              /* 28 bits, then the other 21 */
        add_number((u32)(keys >> 28), 3);
        add_number(unit_pads_held(), 3);
        for (i = 0; i < 5; i++) add_number((u32)encoder_count[i] & 0x3FFFu, 2);
        finish();
        return 1;
    }
    case PROFILE:
        if (answer_step++) return 0;
        begin(PROFILE);
        add((u8)profile_running);
        add_number(profile_count, 5);
        add_number((u32)profile_samples, 5);
        add_number(PROFILE_SAMPLES, 3);
        add_number(profile_interval_us, 3);
        finish();
        return 1;
    case APP_BEGIN: case APP_END: case APP_DATA:
        if (answer_step++) return 0;
        begin(answering);
        if (answering == APP_DATA) add_number(app_next, 5);
        finish();
        return 1;
    case HELLO:
        if (answer_step++) return 0;
        begin(HELLO);
        add_text("ENAGA " ENAGA_VERSION " ");
        add_dec(DEBUG_PROTOCOL);
        finish();
        return 1;
    default: return 0;
    }
}

/* The next log message into `message`, or 0 if none is waiting. */
static int next_log(void)
{
    u32 oldest = log_count > LOG_LINES ? log_count - LOG_LINES : 0;
    if (!log_on || log_next == log_count) return 0;
    if (log_next < oldest) {                   /* overwritten before they went */
        begin(LOST);
        add_number(oldest - log_next, 3);
        finish();
        log_next = oldest;
        return 1;
    }
    begin(LOG_ON);
    add_number(log_next, 3);
    add_text(log_lines[log_next % LOG_LINES]);
    finish();
    log_next++;
    return 1;
}

/* ---- Requests ---- */

static void start(const u8 *request, u32 request_bytes)
{
    int command = request_bytes ? request[0] : -1;
    switch (command) {
    case LOG_ON:
        log_on = 1;
        log_next = log_count > LOG_LINES ? log_count - LOG_LINES : 0;
        break;
    case LOG_OFF:
        log_on = 0;
        break;
    case HELLO:
    case STATUS:
    case INPUT:
        answering = command;
        answer_step = 0;
        break;
    case SCREEN:
        memcpy(screen, canvas, sizeof screen);
        screen_number = 0;
        answering = command;
        answer_step = 0;
        break;
    case SCREEN_CHANGED:
        screen_changes(request_bytes == 2 ? request[1] : 0);
        answering = command;
        answer_step = 0;
        break;
    case KEY: case TURN: case PAD: case PRESSURE: case RELEASE: {
        int refused = 0;
        if (command == RELEASE) remote_release();
        else if (request_bytes != (command == TURN ? 4u : 3u)) refused = 1;
        else if (command == KEY) refused = remote_key(request[1], request[2]) < 0;
        else if (command == TURN) {
            int detents = request[2] | request[3] << 7;
            if (request[1] >= 5) refused = 1;
            else remote_turn(request[1], detents & 0x2000 ? detents - 0x4000 : detents);
        } else if (command == PAD) refused = remote_pad(request[1], request[2]) < 0;
        else refused = remote_pressure(request[1], request[2]) < 0;
        if (refused) {
            error(command, "NOT ALLOWED");
            answering = -1;
            return;
        }
        input_pass = kernel_passes;
        answering = command;
        answer_step = 0;
        break;
    }
    case APP_BEGIN: case APP_DATA: case APP_END: {
        static u8 data[APP_CHUNK];
        const char *refused = "BAD REQUEST";
        u32 number = 0, n = 0, i;
        if (command != APP_END && request_bytes >= 6) {
            for (i = 0; i < 5; i++) number |= (u32)request[1 + i] << (7 * i);
            n = unpack8(request + 6, request_bytes - 6, data, sizeof data);
        }
        if (command == APP_BEGIN && request_bytes >= 6) refused = apps_receive_begin(data, n, number);
        else if (command == APP_DATA && request_bytes >= 6) {
            refused = apps_receive_data(number, data, n);
            app_next = number + n;
        } else if (command == APP_END && request_bytes >= 2) {
            char folder[APPS_FOLDER];
            for (i = 0; i + 2 < request_bytes && i < APPS_FOLDER - 1; i++) folder[i] = (char)request[2 + i];
            folder[i] = 0;
            refused = apps_receive_end(request[1] & 1, (request[1] >> 1) & 1, folder);
        }
        if (refused) {
            error(command, refused);
            answering = -1;
            return;
        }
        answering = command;
        answer_step = 0;
        break;
    }
    case APPS: {
        int n = files_mounted() ? apps_scan(apps_listed, APPS_LISTED) : -2;
        if (n == -2) { error(command, "NO CARD"); answering = -1; return; }
        apps_count = n < 0 ? 0 : n > APPS_LISTED ? APPS_LISTED : n;   /* no /ENAGA/APPS: none */
        answering = command;
        answer_step = 0;
        break;
    }
    case FILE_INFO: case FILE_BEGIN: case FILE_DATA: case FILE_END: {
        static u8 data[APP_CHUNK];
        char path[256];
        const char *refused = "BAD REQUEST";
        u32 number = 0, crc = 0, i, n;
        if (command == FILE_INFO) {            /* 0F <path> */
            int r;
            for (i = 0; i + 1 < request_bytes && i < sizeof path - 1; i++) path[i] = (char)request[1 + i];
            path[i] = 0;
            file_size = 0;
            r = card_file_info(path, &file_size);
            refused = r == -1 ? "BAD PATH" : r == -2 ? "NO CARD" : 0;
            file_there = r == 1;
        } else if (command == FILE_BEGIN && request_bytes >= 11) {   /* 10 <size: 5> <crc: 5> <path> */
            for (i = 0; i < 5; i++) number |= (u32)request[1 + i] << (7 * i);
            for (i = 0; i < 5; i++) crc |= (u32)request[6 + i] << (7 * i);
            for (i = 0; i + 11 < request_bytes && i < sizeof path - 1; i++) path[i] = (char)request[11 + i];
            path[i] = 0;
            refused = card_file_begin(path, number, crc);
        } else if (command == FILE_DATA && request_bytes >= 6) {     /* 11 <offset: 5> enc(bytes) */
            for (i = 0; i < 5; i++) number |= (u32)request[1 + i] << (7 * i);
            n = unpack8(request + 6, request_bytes - 6, data, sizeof data);
            refused = card_file_data(number, data, n);
        } else if (command == FILE_END) {                            /* 12 */
            refused = card_file_end();
        }
        if (refused) {
            error(command, refused);
            answering = -1;
            return;
        }
        answering = command;
        answer_step = 0;
        break;
    }
    case PROFILE:                              /* 0E op [interval: 2 x 7 bits]: op 1 start, 0 stop, 2 ask */
        if (request_bytes >= 2 && request[1] == 1)
            profile_start(request_bytes >= 4 ? (u32)request[2] | (u32)request[3] << 7 : 1013u);
        else if (request_bytes >= 2 && request[1] == 0)
            profile_stop();
        answering = PROFILE;
        answer_step = 0;
        break;
    case PEEK: {
        u32 address = 0, i;
        for (i = 0; i < 5 && 1 + i < request_bytes; i++) address |= (u32)request[1 + i] << (7 * i);
        if (request_bytes != 7 || !peek_allowed(address, request[6])) {
            error(PEEK, "NOT ALLOWED");
            answering = -1;
            return;
        }
        peek_address = address;
        peek_words = request[6];
        answering = PEEK;
        answer_step = 0;
        break;
    }
    default:
        error(command < 0 ? 0 : command, "UNKNOWN");
        answering = -1;
        return;
    }
    message_bytes = message_sent = 0;          /* a new request replaces what was being sent */
}

void usb_debug_byte(u8 byte)                   /* a byte the computer sent on the debug cable */
{
    if (byte == 0xF0) { receiving = 1; request_bytes = 0; return; }
    if (!receiving) return;
    if (byte == 0xF7) {
        receiving = 0;
        /* 7D 45 <command> ...: anything else on this cable is not for us */
        if (request_bytes >= 3 && request[0] == 0x7D && request[1] == 0x45) {
            u32 i;
            u32 slot = (pending_head + (u32)has_pending) % PENDING_MAX;
            if (has_pending == PENDING_MAX) return;   /* a script sending faster than it reads: dropped */
            for (i = 2; i < request_bytes; i++) pending[slot][i - 2] = request[i];
            pending_bytes[slot] = request_bytes - 2;
            has_pending++;
            request_ms = timer_ms();
            usb_debug_requests++;
        }
        return;
    }
    if (byte & 0x80) { receiving = 0; return; }   /* any other status byte ends a SysEx */
    if (request_bytes < REQUEST_MAX) request[request_bytes++] = byte;
}

/* Main loop, after cable 0's MIDI out has gone: sends what TinyUSB takes. */
void usb_debug_poll(void)
{
    if (!tud_mounted()) {
        log_on = 0; answering = -1; message_bytes = message_sent = 0; receiving = 0; has_pending = 0;
        if (remote_active) remote_release();
        return;
    }
    if (remote_active && !has_pending && timer_ms() - request_ms > REMOTE_HOLD_MS) remote_release();
    if (!log_on && answering < 0 && !has_pending && message_sent == message_bytes) { progress_ms = timer_ms(); return; }
    for (;;) {
        if (message_sent < message_bytes) {
            if (!send_some()) break;
            continue;
        }
        if (has_pending) {                     /* between messages: the request waiting starts */
            u32 slot = pending_head;
            pending_head = (pending_head + 1) % PENDING_MAX;
            has_pending--;
            start(pending[slot], pending_bytes[slot]);
            continue;
        }
        int next = next_answer();
        if (next > 0) continue;
        if (next == 0) answering = -1;         /* -1: the answer waits for a frame; log lines go meanwhile */
        if (!next_log()) { progress_ms = timer_ms(); return; }
    }
    if (timer_ms() - progress_ms > DEBUG_STALL_MS) {   /* the computer stopped reading: nothing more after the */
        log_on = 0;                                    /* message under way, which ends whole if it ever reads */
        answering = -1;
        if (remote_active) remote_release();           /* and nothing stays held by a computer gone quiet */
    }
}
