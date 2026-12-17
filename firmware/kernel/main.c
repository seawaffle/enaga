#include "kernel.h"
#include "logo.h"

/* Enaga start-up and the main loop.
 *
 * Start-up follows an order proven on the unit: power hold, time-stamp counter, keys, timer, encoders,
 * display, the panel MCU link (90, B1, A0), audio, card. Before any of it Enaga sets its own cache
 * configuration (hal/cache.c) and logs the one it was handed. Then interrupts are enabled, the
 * boot policy picks an app (apps.c apps_boot) or opens the menu, and kernel_loop runs: inputs become events for the app, `update` runs every pass,
 * `draw` every 50 ms, or as often as the app asks (frame_rate), with the frame sent by EDMA (the loop keeps running while it goes out; a frame still in
 * flight delays the next draw), and the power key held one second switches the unit off. With no app
 * (none found, or one that failed) Enaga shows its own status page. Each pass feeds the watchdog (watchdog.c).
 *
 * Pads are delivered raw, as press / release with velocity, and as pressure while held (on_pad). Keys are debounced in keys.c.
 *
 * F1 + POWER opens the Enaga menu (menu.c) and closes it again; F1 held through start-up opens it instead of an
 * app. While the menu is open the app is paused: inputs go to the menu, and update and draw are not called. An
 * app gets a release for every key and pad press it was given (when the menu opens, at once), and none for a press
 * it was not. An app can also open the menu (open_menu): it opens after the app's callback returns.
 *
 * The debug port (usb_debug.c) can press keys, turn knobs and press pads from a computer (remote_*): keys join the
 * switch word, so they make the same events and chords as the unit's own (POWER only with F1, for the menu: a
 * computer cannot switch the unit off); knobs add detents; pads give press, pressure and release (no raw readings).
 * While remote input is in use a mark shows at the top right of the screen, and any key, knob or pad on the unit
 * takes over: everything held from the computer is let go.
 *
 * Settings (settings.c) are read after the card is mounted: the volume, the display's brightness, the pad
 * thresholds, and AUTO OFF, which switches off after that long without a key, knob, pad press or POWER, unless the
 * app says it is busy. */

extern char __bss_start[], __bss_end[];
static u64 last_keys, last_physical;        /* the switch word as delivered (with remote keys), and the unit's own */
static int encoder_last[5];
static u32 a0_last_ms, a0_sent;
static int power_seen_up, power_was_down, power_chord;
static u64 app_keys;                         /* keys down that the app was told of */
static u16 app_pads;                         /* pads likewise */
volatile u32 kernel_stage, kernel_passes;
static u32 power_down_since, last_draw, last_input;
static int powering_off;                     /* survives a stop() that fails or overruns during shutdown */
static int display_dma;                      /* frames by EDMA once the audio engine has powered it */
static u64 remote_keys;                      /* remote input (usb_debug.c): keys held, */
static int remote_power;                     /* POWER held (with F1), */
static int remote_turns[5];                  /* detents not yet delivered, */
static u16 remote_pads;                      /* pads held */
int remote_active;
u32 kernel_drawn;

static void log_clock(void)                  /* "CLOCK 24000 KHZ": TIMER64P0's input as measured, or "CLOCK TSC" */
{
    char line[] = "CLOCK 000000 KHZ";
    u32 k = wall_khz, i;
    if (!k) { log_line("CLOCK TSC"); return; }
    for (i = 11; i >= 6; i--) { line[i] = (char)('0' + k % 10); k /= 10; }
    for (i = 6; line[i] == '0' && i < 11; i++) ;
    if (i > 6) {                              /* no leading zeros */
        u32 j = 6;
        while (line[i]) line[j++] = line[i++];
        line[j] = 0;
    }
    log_line(line);
}

static void log_cache(u32 was, u32 now)     /* "CACHE 443 00>444 FF": L2, L1P, L1D modes and DDR MARs */
{
    static const char hex[] = "0123456789ABCDEF";
    char line[] = "CACHE 000 00>000 00";
    u32 words[2] = { was, now }, i;
    for (i = 0; i < 2; i++) {
        char *p = line + 6 + 7 * i;
        p[0] = hex[words[i] >> 24 & 15];
        p[1] = hex[words[i] >> 16 & 15];
        p[2] = hex[words[i] >> 8 & 15];
        p[4] = hex[words[i] >> 4 & 15];
        p[5] = hex[words[i] & 15];
    }
    log_line(line);
}

static void splash(const char *stage)
{
    static int y = 70;
    gfx_text(10, y, stage, 8);
    y += 10;
    gfx_present();
}

static void poll_for(u32 ms)                  /* a pause in the MCU start messages, reading replies meanwhile */
{
    u32 start = timer_ms();
    while (timer_ms() - start < ms) uart1_poll();
}

/* Pads. A press starts at 1,000 and ends below 750 (PADS MEDIUM; the setting moves both; the original firmware
 * presses at 800). A pad's reading rises over several of
 * the MCU's reports (each pad every 3.8 ms), so the first report over the level says little about how hard it was hit
 * (on the unit it was nearly always just over 800: session 1, docs/hardware.md "Pad readings"). The press is
 * therefore sent at the next report, with velocity from the higher of the two, 127 at PAD_FULL or more: at most
 * one report (3.8 ms) later. A pad released before that still gives its press, then the release. Measured on the
 * unit: a light press reads about 1,500, a hard one about 3,400. */
#define PAD_FULL     3300u
enum { PAD_UP, PAD_RISING, PAD_DOWN };
static u8 pad_state[15];
static u16 pad_peak[15];
static u32 pad_rise_ms[15];                   /* when the reading first crossed the press level: the press's time */

/* Pad pressure, after Lofi-12 XT's (smpltrek-re XF-23). A press starts a countdown of PRESSURE_SETTLE reports (about
 * 150 ms, while the hit settles); the reading then becomes the baseline, and pressing more than PRESSURE_RISE above it
 * turns pressure on until the release. Each report's reading goes through a cube curve, 127 u^3 with u running from
 * the press level to PAD_FULL (the shape of Lofi's curve: steep at the top, a light touch near 0), and the pressure is
 * the mean of the last PRESSURE_MEAN of those, sent when it moves by more than 1. */
#define PRESSURE_SETTLE 40u
#define PRESSURE_RISE   200u
#define PRESSURE_MEAN   9u
static u8 pressure_countdown[15], pressure_on[15], pressure_next[15];
static u16 pressure_base[15];
static short pressure_sent[15];
static u8 pressure_history[15][PRESSURE_MEAN];

/* An input event to the menu or the app. With no app and the menu closed (the status page), OK opens the menu. */
static void deliver(const enaga_event_t *e)
{
    if (e->type != ENAGA_EVENT_PAD) last_input = e->ms;   /* raw readings arrive all the time */
    if (menu_active) { menu_event(e); return; }
    if (!app_current) {
        if (e->type == ENAGA_EVENT_KEY && e->value && e->id == ENAGA_KEY_OK) menu_open(0);
        return;
    }
    if (e->type == ENAGA_EVENT_KEY) {
        u64 bit = (u64)1 << e->id;
        if (e->value) app_keys |= bit;
        else if (app_keys & bit) app_keys &= ~bit;
        else return;
    } else if (e->type == ENAGA_EVENT_PAD_PRESS) {
        app_pads |= (u16)(1u << e->id);
    } else if (e->type == ENAGA_EVENT_PAD_RELEASE) {
        if (!(app_pads & (1u << e->id))) return;
        app_pads &= (u16)~(1u << e->id);
    } else if (e->type == ENAGA_EVENT_PAD_PRESSURE && !(app_pads & (1u << e->id))) {
        return;                               /* only for a press the app was given */
    }
    apps_event(e);
}

static void open_menu(const char *why)       /* the app first lets go of everything it was holding */
{
    enaga_event_t e;
    int i;
    e.ms = timer_ms();
    for (i = 0; i < ENAGA_KEY_COUNT; i++)
        if ((app_keys >> i) & 1) { e.type = ENAGA_EVENT_KEY; e.id = (u16)i; e.value = 0; apps_event(&e); }
    for (i = 0; i < 15; i++)
        if ((app_pads >> i) & 1) { e.type = ENAGA_EVENT_PAD_RELEASE; e.id = (u16)i; e.value = 0; apps_event(&e); }
    app_keys = 0;
    app_pads = 0;
    menu_open(why);
}

static unsigned pressure_curve(unsigned value)
{
    unsigned u;
    if (value <= pad_press_level) return 0;
    if (value >= PAD_FULL) return 127;
    u = 1024u * (value - pad_press_level) / (PAD_FULL - pad_press_level);
    return (127u * ((u * u) >> 10) * u) >> 20;
}

static void pressure_start(int channel)
{
    u32 i;
    pressure_countdown[channel] = PRESSURE_SETTLE;
    pressure_on[channel] = 0;
    pressure_next[channel] = 0;
    pressure_sent[channel] = -1;
    for (i = 0; i < PRESSURE_MEAN; i++) pressure_history[channel][i] = 0;
}

static void pressure_update(int channel, unsigned value, enaga_event_t *e)
{
    u32 i, sum = 0;
    int p;
    pressure_history[channel][pressure_next[channel]] = (u8)pressure_curve(value);
    pressure_next[channel] = (u8)((pressure_next[channel] + 1) % PRESSURE_MEAN);
    if (pressure_countdown[channel] && --pressure_countdown[channel] == 0) pressure_base[channel] = (u16)value;
    if (!pressure_on[channel] && !pressure_countdown[channel] && value > pressure_base[channel] + PRESSURE_RISE)
        pressure_on[channel] = 1;
    if (!pressure_on[channel]) return;
    for (i = 0; i < PRESSURE_MEAN; i++) sum += pressure_history[channel][i];
    p = (int)(sum / PRESSURE_MEAN);
    if (pressure_sent[channel] >= 0 && p - pressure_sent[channel] <= 1 && pressure_sent[channel] - p <= 1) return;
    pressure_sent[channel] = (short)p;
    e->type = ENAGA_EVENT_PAD_PRESSURE; e->value = p;
    deliver(e);
}

static void pad_press(int channel, enaga_event_t *e)
{
    unsigned peak = pad_peak[channel] < PAD_FULL ? pad_peak[channel] : PAD_FULL;
    u32 ms = e->ms;
    pad_state[channel] = PAD_DOWN;
    e->type = ENAGA_EVENT_PAD_PRESS;
    e->value = peak <= pad_press_level ? 1 : 1 + (int)(126u * (peak - pad_press_level) / (PAD_FULL - pad_press_level));
    e->ms = pad_rise_ms[channel];             /* the hit, not the report after it that gave the velocity */
    deliver(e);
    e->ms = ms;
}

/* ms: when the reading arrived (uart1.c), which a busy main loop can make earlier than now. */
static void on_pad(int channel, unsigned value, u32 ms)
{
    enaga_event_t e;
    if (channel >= 15) { battery_reading(value); return; }   /* channel 15 is the battery (power.c) */
    e.id = (u16)channel; e.ms = ms;
    if (pad_state[channel] == PAD_UP && value >= pad_press_level) {
        if (remote_active) remote_release();  /* the unit's own pad takes over */
        pad_state[channel] = PAD_RISING;
        pad_peak[channel] = (u16)value;
        pad_rise_ms[channel] = ms;
        pressure_start(channel);
    } else if (pad_state[channel] == PAD_RISING) {
        if (value > pad_peak[channel]) pad_peak[channel] = (u16)value;
        pad_press(channel, &e);
    }
    if (pad_state[channel] == PAD_DOWN && value < pad_release_level) {
        pad_state[channel] = PAD_UP;
        e.type = ENAGA_EVENT_PAD_RELEASE; e.value = 0;
        deliver(&e);
    }
    if (pad_state[channel] != PAD_UP) pressure_update(channel, value, &e);
    e.type = ENAGA_EVENT_PAD; e.value = (int)value;
    deliver(&e);
}

/* ---- Remote input, from the debug port (usb_debug.c) ---- */

int remote_key(int key, int down)
{
    if (key == REMOTE_POWER) {
        if (down && !((last_keys >> ENAGA_KEY_F1) & 1)) return -1;   /* POWER alone switches off: not from a computer */
        remote_power = down;
    } else if (key < 0 || key >= ENAGA_KEY_COUNT) {
        return -1;
    } else if (down) {
        remote_keys |= (u64)1 << key;
    } else {
        remote_keys &= ~((u64)1 << key);
    }
    remote_active = 1;
    return 0;                                 /* delivered by the next poll_inputs, as a change in the switch word */
}

void remote_turn(int encoder, int detents)
{
    if (encoder < 0 || encoder >= 5) return;
    remote_turns[encoder] += detents;
    remote_active = 1;
}

int remote_pad(int pad, int velocity)
{
    enaga_event_t e;
    u16 bit;
    if (pad < 0 || pad >= 15 || velocity < 0 || velocity > 127) return -1;
    bit = (u16)(1u << pad);
    e.id = (u16)pad; e.ms = timer_ms();
    if (velocity && !(remote_pads & bit)) {
        remote_pads |= bit;
        e.type = ENAGA_EVENT_PAD_PRESS; e.value = velocity;
        deliver(&e);
    } else if (!velocity && (remote_pads & bit)) {
        remote_pads &= (u16)~bit;
        e.type = ENAGA_EVENT_PAD_RELEASE; e.value = 0;
        deliver(&e);
    }
    remote_active = 1;
    return 0;
}

int remote_pressure(int pad, int pressure)
{
    enaga_event_t e;
    if (pad < 0 || pad >= 15 || pressure < 0 || pressure > 127 || !(remote_pads & (1u << pad))) return -1;
    e.type = ENAGA_EVENT_PAD_PRESSURE; e.id = (u16)pad; e.value = pressure; e.ms = timer_ms();
    deliver(&e);
    return 0;
}

u64 unit_keys_held(void)
{
    return last_physical | (u64)(power_key_down() != 0) << REMOTE_POWER;
}

u32 unit_pads_held(void)
{
    u32 held = 0;
    int i;
    for (i = 0; i < 15; i++) if (pad_state[i] != PAD_UP) held |= 1u << i;
    return held;
}

void remote_release(void)                     /* keys go up at the next poll_inputs; pads at once */
{
    int i;
    remote_keys = 0;
    remote_power = 0;
    for (i = 0; i < 5; i++) remote_turns[i] = 0;
    for (i = 0; i < 15; i++)
        if ((remote_pads >> i) & 1) remote_pad(i, 0);
    remote_active = 0;
}

/* A 3 x 3 square at the top right while remote input is in use: on the display only. The canvas gets its pixels
 * back after the frame has been converted, so apps that draw only what changed never keep it, and the debug
 * port's SCREEN shows the app's frame as drawn. */
static u8 under_mark[9];

static void remote_mark(int on)
{
    int x, y;
    for (y = 0; y < 3; y++)
        for (x = 0; x < 3; x++) {
            u8 *pixel = &canvas[y * CANVAS_W + 125 + x];
            if (on) { under_mark[3 * y + x] = *pixel; *pixel = 15; } else *pixel = under_mark[3 * y + x];
        }
}

int status_scroll;                            /* menu.c moves it; clamped here */

static void status_page(u32 ms)
{
    u32 i, first, kept = log_count < LOG_LINES ? log_count : LOG_LINES;
    int most = kept > 5 ? (int)kept - 5 : 0;
    gfx_clear(0);
    gfx_text(0, 0, ENAGA_VERSION " " ENAGA_BUILD, 15);   /* the build: firmware/build.py build_id */
    gfx_dec(96, 0, (int)(ms / 1000u), 8);
    gfx_text(0, 12, app_status, 15);
    if (app_name[0]) gfx_text(0, 21, app_name, 10);
    if (crash_reason[0]) gfx_text(0, 30, crash_reason, 15);
    if (crash_efr) {                          /* the exception that dropped the app: PC, EFR's flag, IERR */
        /* EFR as a letter: S software (SWE, bit 0), I internal (bit 1, with IERR), E external (bit 30: the backstop),
         * N NMI (bit 31) */
        char flag[2] = {crash_efr & 1u ? 'S' : crash_efr & 2u ? 'I' : crash_efr & (1u << 30) ? 'E'
                        : crash_efr & (1u << 31) ? 'N' : '?', 0};
        gfx_hex(0, 39, crash_pc, 8, 12);
        gfx_text(54, 39, flag, 12);
        gfx_hex(66, 39, crash_ierr, 3, 12);
    } else if (usb_audio_out_streaming() || usb_audio_in_streaming() || usb_audio_out_packets || usb_audio_in_packets) {
        /* USB audio: packets from the computer (O) and to it (I) since start-up, each streaming direction bright */
        gfx_text(0, 39, "UA O", 10);
        gfx_dec(24, 39, (int)(usb_audio_out_packets % 100000u), usb_audio_out_streaming() ? 15 : 8);
        gfx_text(66, 39, "I", 10);
        gfx_dec(72, 39, (int)(usb_audio_in_packets % 100000u), usb_audio_in_streaming() ? 15 : 8);
    }
    gfx_text(0, 48, "AUDIO", 10);
    gfx_dec(36, 48, audio_status, 15);
    gfx_dec(54, 48, (int)(audio_blocks % 100000u), 15);
    gfx_text(96, 48, "H", 10);                /* headphones in (GP3[8], docs/hardware.md "Audio") */
    gfx_dec(102, 48, audio_headphones(), 15);
    gfx_text(0, 57, "LOAD", 10);              /* average, peak (per mille) and overruns */
    gfx_dec(30, 57, (int)((audio_cycles_smooth >> 8) / (AUDIO_BUDGET_CYCLES / 1000u)), 15);
    gfx_dec(54, 57, (int)(audio_cycles_peak / (AUDIO_BUDGET_CYCLES / 1000u)), 15);
    gfx_dec(78, 57, (int)audio_overruns, 15);
    gfx_text(96, 57, "B", 10);                /* battery level, or - on USB or adapter power (power.c) */
    if (battery_level() < 0) gfx_text(102, 57, "-", 15); else gfx_dec(102, 57, battery_level(), 15);
    /* The SD card: sectors read and written since start-up, and the last failure (code, command, MMCST0 low byte):
     * "SD R1234 W56 E-2 C24 10". */
    gfx_text(0, 66, "SD", 10);
    gfx_text(18, 66, "R", 8); gfx_dec(24, 66, (int)sd_reads, 15);
    gfx_text(66, 66, "W", 8); gfx_dec(72, 66, (int)sd_writes, 15);
    if (sd_io_error) {
        gfx_text(0, 75, "E", 8); gfx_dec(6, 75, sd_io_error, 15);
        gfx_text(30, 75, "C", 8); gfx_dec(36, 75, (int)sd_io_command, 15);
        gfx_hex(60, 75, sd_io_status, 4, 15);
    }
    /* The last five log lines, or earlier ones scrolled back to (UP / DOWN or VALUE), with how far back at the right. */
    status_scroll = status_scroll < 0 ? 0 : status_scroll > most ? most : status_scroll;
    first = log_count - (kept < 5 ? kept : 5) - (u32)status_scroll;
    for (i = first; i < first + (kept < 5 ? kept : 5); i++)
        gfx_text(0, 84 + 9 * (int)(i - first), log_lines[i % LOG_LINES], 8);
    if (status_scroll) { gfx_text(108, 75, "-", 10); gfx_dec(114, 75, status_scroll, 10); }
}

static void shutdown_with(const char *text)
{
    int n = 0;
    while (text[n]) n++;
    powering_off = 1;
    settings_commit();                        /* a change on the settings page not yet left */
    apps_unload();
    gfx_clear(0);
    gfx_text(64 - 3 * n, 60, text, 15);       /* centred: 6 px a character */
    gfx_present();
    uart1_send(0xB2);                         /* the original firmware's order: B2, DAC mute, C2, hold release */
    audio_mute();
    uart1_send(0xC2);
    delay_us(50000);
    power_off();
    irq_global_disable();                     /* if the rail stays up, the watchdog would replace BYE with a crash */
    backstop_stop();                          /* and so would the backstop */
    for (;;)
        ;
}

static void shutdown(void) { shutdown_with("BYE"); }

/* While the battery is empty: a bar over the bottom of whatever is on screen, counting down to the switch-off. */
static void battery_warning(u32 ms)
{
    int left = battery_seconds_left(ms), x, y;
    if (left < 0) return;
    for (y = 117; y < 128; y++) for (x = 0; x < 128; x++) gfx_pixel(x, y, (ms / 500u) & 1 ? 0 : 3);
    gfx_text(2, 119, "BATTERY EMPTY: OFF", 15);
    gfx_dec(112, 119, left, 15);
}

static void poll_inputs(u32 ms)
{
    u64 physical = keys_poll(ms), keys, changed;
    int i;
    enaga_event_t e;
    e.ms = ms;
    if (physical != last_physical) {          /* the unit's own keys take over from remote input */
        last_physical = physical;
        if (remote_active) remote_release();
    }
    keys = physical | remote_keys;
    changed = keys ^ last_keys;
    for (i = 0; changed && i < ENAGA_KEY_COUNT; i++)
        if ((changed >> i) & 1) {
            e.type = ENAGA_EVENT_KEY; e.id = (u16)i; e.value = (int)((keys >> i) & 1);
            deliver(&e);
        }
    last_keys = keys;
    encoders_poll();
    for (i = 0; i < 5; i++)
        if (encoder_count[i] != encoder_last[i] && remote_active) remote_release();   /* likewise its knobs */
    for (i = 0; i < 5; i++)
        if (encoder_count[i] != encoder_last[i] || remote_turns[i]) {
            e.type = ENAGA_EVENT_ENCODER; e.id = (u16)i; e.value = encoder_count[i] - encoder_last[i] + remote_turns[i];
            encoder_last[i] = encoder_count[i];
            remote_turns[i] = 0;
            if (e.value) deliver(&e);
        }
    uart1_poll();                             /* pads arrive through on_pad */
    if (uart1_dma_failed == 1) {              /* said once: the panel's bytes by interrupt from here */
        uart1_dma_failed = 2;
        log_line("UART1 DMA FAILED");
    }
    if (usb_poll(ms)) last_input = ms;        /* USB MIDI bytes into the parser */
    if (midi_poll(ms)) last_input = ms;       /* MIDI goes to the app even while the menu is open */
    clock_poll();                             /* transport events likewise */
    if (!mcu_replies && ms - a0_last_ms >= 2000) {   /* the MCU may have missed the first A0: ask again */
        a0_last_ms = ms;
        uart1_send(0xA0);
        a0_sent++;
    }
}

/* POWER held a second switches off. Pressed while F1 is down it opens or closes the menu instead (on the press,
 * F1 first), and holding it on then does not switch off. Pressed on STOCK FIRMWARE's page once the file is checked,
 * it starts the original firmware (stock.c), which needs POWER held as it starts. */
static void poll_power(u32 ms)
{
    if (!power_key_down() && !remote_power) {
        power_seen_up = 1;                    /* a hand still on the key from switching on never counts */
        power_was_down = power_chord = 0;
    } else if (power_seen_up) {
        if (!power_was_down) {
            power_was_down = 1;
            power_down_since = ms;
            last_input = ms;
            if (!((last_keys >> ENAGA_KEY_F1) & 1) && !remote_power && stock_ready()) stock_start();
            if ((last_keys >> ENAGA_KEY_F1) & 1) {
                power_chord = 1;
                if (!menu_active) open_menu(0);
                else menu_close();
            }
        } else if (!power_chord && ms - power_down_since >= 1000) {
            shutdown();
        }
    }
}

/* Every DRAW_MS, or sooner when the app asked for it (frame_rate) and has the screen. The extra frames give way to
 * the card: none while a stream is running low, since a draw holds up the loop that feeds it. */
static int draw_due(u32 ms)
{
    u32 since = ms - last_draw;
    if (since >= DRAW_MS) return 1;
    return app_current && !menu_active && since >= app_frame_ms && !files_streams_low();
}

void kernel_loop(void)
{
    int busy, filing, marked;
    irq_global_enable();
    if (powering_off) shutdown();                /* the app failed in stop() on the way out */
    if (!app_current) {                          /* start-up with no app, or an app was just dropped */
        leds_off();
        app_keys = 0;
        app_pads = 0;
        if (crash_reason[0]) {                   /* a crash: the status page shows why (OK: the menu) */
            menu_active = menu_status = 0;
            last_keys = last_physical = keys_reset(timer_ms());  /* a key the app was handling when it hung is not pressed again */
            remote_release();
        }
    }
    for (;;) {
        u32 ms = timer_ms();
        kernel_passes++;
        kernel_stage = 1;
        watchdog_feed();
        poll_inputs(ms);
        kernel_stage = 2;
        if (app_current && !menu_active && app_current->update)   /* the time now: this pass's input may have */
            APP_CALL(app_current->update(app_current->context, timer_ms()));   /* started the app, whose init read ms() */
        if (app_menu_request) {                     /* open_menu, from any of the app's callbacks */
            app_menu_request = 0;
            if (app_current && !menu_active) open_menu(0);
        }
        apps_service(ms);
        menu_service(ms);
        kernel_stage = 8;
        filing = files_service(ms);                 /* the card-detect pin, then queued file work (files.c) */
        kernel_stage = 3;
        poll_power(ms);
        if (settings_auto_off_ms && !app_keep_on && !menu_drive && (int32_t)(ms - last_input) >= (int32_t)settings_auto_off_ms)
            shutdown();                             /* signed: events stamped since this pass's ms are newer than it */
        if (battery_poll(ms)) shutdown_with("BATTERY EMPTY");
        kernel_stage = 4;
        busy = display_dma ? oled_dma_poll() : 0;   /* also releases the chip select after a frame */
        if (!busy && draw_due(ms)) {                /* a frame still in flight delays the next draw */
            last_draw = ms;
            kernel_stage = 5;
            if (menu_active && !menu_status) menu_draw();
            else if (app_current && !menu_active && app_current->draw) APP_CALL(app_current->draw(app_current->context, canvas));
            else status_page(ms);
            battery_warning(ms);
            kernel_drawn = kernel_passes;
            kernel_stage = 6;
            marked = remote_active;
            if (marked) remote_mark(1);
            if (display_dma) gfx_present_dma(); else gfx_present();   /* the canvas is converted before these return */
            if (marked) remote_mark(0);
        }
        kernel_stage = 7;
        /* Sleep until the next interrupt: the audio block (every 1.33 ms), the timer (10 ms), MIDI and USB; the
         * panel MCU's bytes come by EDMA and wake nothing (uart1.c). So a pass still runs at least 750 times a
         * second, more often than the original firmware polls the encoders (each 1 ms tick). Work an interrupt
         * leaves after this pass's polls waits at most for the next one; nothing is lost (the panel's ring holds
         * 650 ms).
         * Not while file requests are queued: they continue on the next pass at once. The app's background job
         * (worker.c) runs here instead of the sleep, for a slice, unless the menu has paused the app. */
        if (filing) continue;
        if (app_current && !menu_active && worker_running()) {
            kernel_stage = 9;
            worker_slice();
        } else {
            __asm__ volatile("idle\n\t.global kernel_idle\nkernel_idle:" ::: "memory");   /* the profiler's (idle):
                                                 an interrupt here returns to kernel_idle (usb_debug.py profile) */
        }
    }
}

void main(void)
{
    char *p, why[40];
    int boot_menu;
    tsc_enable();
    /* GPIO on before anything uses it, as the original firmware's board set-up does. The bootloader leaves it
     * on (code that never enables it has driven the power hold and read keys on a unit), so this changes
     * nothing there, but it lets Enaga start from a power-on state too. */
    psc_enable(PSC1, PSC1_GPIO);
    power_hold();
    for (p = __bss_start; p < __bss_end; p++) *p = 0;
    cache_setup();
    device_detect();                          /* before anything can reuse the bootloader's memory */
    stock_boot();                             /* likewise: its copy for STOCK FIRMWARE's way back */
    psc_disable(PSC0, PSC0_SPI0);             /* the flash, which only the bootloader reads: its clock off */
    irq_init();
    exceptions_enable();
    keys_init();
    timer_init();
    encoders_init();
    if (oled_init() < 0) fault(2);
    gfx_clear(0);
    gfx_art((CANVAS_W - LOGO_LARGE_W) / 2, 14, &logo_large[0][0], LOGO_LARGE_W, LOGO_LARGE_H);
    gfx_text((CANVAS_W - 5 * 6) / 2, 44, "ENAGA", 15);
    gfx_text((CANVAS_W - (int)(sizeof ENAGA_VERSION - 1) * 6) / 2, 54, ENAGA_VERSION, 8);
    if (gfx_present() < 0) fault(4);
    splash("MCU");
    uart1_init();
    pad_callback = on_pad;
    uart1_send(0x90);                         /* the original firmware's start-up messages, 50 ms apart */
    poll_for(50);
    uart1_send(0xB1);
    poll_for(50);
    uart1_send(0xA0);
    a0_sent = 1;
    a0_last_ms = timer_ms();
    leds_forget();                            /* whatever the panel shows now: every LED off */
    leds_off();
    splash("AUDIO");
    audio_init();
    display_dma = audio_status == 0 || audio_status <= -3;   /* -1/-2: EDMA never powered */
    splash("CARD");
    files_init();
    apps_mount();
    settings_load();
    files_write_probe();
    last_keys = last_physical = keys_reset(timer_ms());   /* keys held through start-up do not become events */
    boot_menu = (last_keys >> ENAGA_KEY_F1) & 1;   /* F1 held through start-up: the menu, no app */
    uart1_irq_start();                        /* the MCU's bytes by EDMA from here (start-up may have lost some) */
    irq_enable(1u << IRQ_UART1);
    uart0_init();                             /* MIDI DIN */
    irq_enable(1u << IRQ_UART0);
    clock_init();                             /* SYNC IN / OUT */
    irq_enable(1u << IRQ_GPIO7);
    usb_init();                               /* USB MIDI: PHY, then connect */
    irq_enable(1u << IRQ_USB0);
    irq_global_enable();                      /* audio blocks start being serviced (silence until an app) */
    log_line("ENAGA " ENAGA_VERSION " " ENAGA_BUILD);
    log_cache(cache_entry_config(), cache_config());   /* the second line: hardware.md "Checks on a unit" step 2 */
    log_clock();
    log_line(device_name);
    stock_log();
    watchdog_start();
    sleep_setup();                            /* from here IDLE powers the megamodule down (timer.c) */
    last_input = timer_ms();
    if (apps_boot(boot_menu, why, sizeof why)) menu_open(why);
    kernel_loop();
}
