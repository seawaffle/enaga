#include "kernel.h"
#include "ff.h"
#include "loader.h"

/* App hosting: mount the card, find the apps under /ENAGA/APPS, load one, give it the host table, route events
 * and the audio callback to it, and recover when it fails. The boot policy (last app, the only app, else the
 * Enaga menu) and switching apps are below.
 *
 * Memory (docs/design.md "Memory"): Enaga below ENAGA_APP_BASE; the app's image from there, and its heap
 * from the end of the image (rounded up to 4 KiB) to ENAGA_APP_LIMIT, the end of DDR. */
#define APPS_DIR  "/ENAGA/APPS"

const enaga_app_t *app_current;
volatile int app_busy;
volatile int app_calling;
volatile u32 app_call_start;
char app_status[32];
char app_name[ENAGA_NAME_BYTES];
char crash_reason[48];

static void copy_text(char *dst, unsigned size, const char *src)
{
    unsigned i;
    for (i = 0; i + 1 < size && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}
static void set_status(const char *s) { copy_text(app_status, sizeof app_status, s); }

static void host_log(const char *text) { log_line(text); }
static uint32_t host_ms(void) { return timer_ms(); }
static void host_fatal(const char *reason) { apps_fatal(reason); }
static void host_text(u8 *target, int x, int y, const char *text, u8 grey)
{
    if (target == canvas) gfx_text(x, y, text, grey);
}
static void host_text_scaled(u8 *target, int x, int y, const char *text, u8 grey, uint32_t scale)
{
    if (target == canvas && scale - 1u < ENAGA_TEXT_SCALE_MAX) gfx_text_scaled(x, y, text, grey, (int)scale);
}
static uint32_t host_audio_load(void) { return audio_cycles_last / (AUDIO_BUDGET_CYCLES / 1000u); }
static uint32_t host_audio_load_peak(void) { return audio_cycles_peak / (AUDIO_BUDGET_CYCLES / 1000u); }
static uint32_t host_audio_load_average(void) { return (audio_cycles_smooth >> 8) / (AUDIO_BUDGET_CYCLES / 1000u); }
static uint32_t host_audio_load_max(int32_t reset)
{
    u32 cycles = audio_cycles_window;
    if (reset) audio_cycles_window = 0;      /* a block finishing meanwhile may be lost from the next window: fine */
    return cycles / (AUDIO_BUDGET_CYCLES / 1000u);
}
static uint32_t host_audio_overruns(void) { return audio_overruns - audio_overruns_base; }
static void host_led(uint32_t led, uint32_t red, uint32_t green, uint32_t blue) { leds_set(led, red, green, blue); }
volatile int app_menu_request;
int app_keep_on;
static void host_open_menu(void) { app_menu_request = 1; }          /* main.c opens it after the callback */
static void host_set_busy(uint32_t busy) { app_keep_on = busy != 0; }
static void host_speaker(uint32_t on) { audio_speaker_app = on != 0; audio_speaker_apply(); }
static int32_t host_headphones(void) { return audio_headphones(); }
static uint32_t host_device(void) { return device_id; }
static int32_t host_battery(void) { return battery_level(); }
static int32_t host_input(uint32_t source, uint32_t level) { return audio_input(source, level); }
static int32_t host_input_gain(uint32_t half_db) { return audio_input_gain(half_db); }
u32 app_frame_ms = DRAW_MS;
static int32_t host_frame_rate(uint32_t fps)
{
    if (fps < ENAGA_FRAME_RATE || fps > ENAGA_FRAME_RATE_MAX) return -1;
    app_frame_ms = 1000u / fps;
    return 0;
}
static int32_t host_midi_send(uint32_t ports, const uint8_t *data, uint32_t bytes) { return midi_send(ports, data, bytes); }
static uint32_t host_midi_channel(void) { return (uint32_t)midi_channel_setting; }
static int32_t host_clock_control(uint32_t command, int32_t value) { return clock_control(command, value); }
static uint32_t host_clock_ticks(enaga_clock_tick_t *ticks, uint32_t max) { return clock_ticks(ticks, max); }
static int32_t host_usb_outputs(void) { return usb_audio_outputs(); }
static void host_usb_send(uint32_t out, const float *stereo, uint32_t frames) { usb_audio_send(out, stereo, frames); }

enaga_host_t app_host = {                     /* heap filled in per app by load_path */
    ENAGA_ABI_VERSION, sizeof(enaga_host_t), 0, 0,
    host_log, host_ms, host_fatal, ENAGA_SAMPLE_RATE, AUDIO_FRAMES, host_text, host_audio_load, host_audio_load_peak,
    host_led,
    files_open, files_close, files_size, files_seek, files_info, files_remove, files_make_folder,
    files_read_all, files_save, files_read, files_write, files_load, files_list, files_data_folder,
    files_stream_open, files_stream_create, files_stream_read, files_stream_write, files_stream_status,
    files_stream_close,
    host_open_menu, host_set_busy, host_speaker, host_headphones, host_device, host_input, host_midi_send,
    host_midi_channel, host_clock_control, clock_state, host_clock_ticks, host_battery, host_usb_send,
    host_usb_outputs, worker_start, worker_yield, worker_running, host_audio_load_average, host_audio_load_max,
    host_audio_overruns, host_input_gain, files_rename,
    host_text_scaled, host_frame_rate, copy_start, copy_done, files_stream_seek, files_space,
};

static void cache_sync(uint32_t address, uint32_t bytes)   /* the loader calls this just before the app's entry */
{
    cache_wbinv((void *)address, bytes);
    watchdog_feed();                          /* from here a hang is the app's (constructors, init) */
    app_call_start = tsc_read();
    app_busy = 1;
}

static int mount_result;

static void release_app_state(void)          /* main context: what the kernel holds for an app, back to defaults */
{
    app_keep_on = 0;
    app_menu_request = 0;
    audio_speaker_app = 1;                    /* the next app starts with the speaker as the setting says */
    audio_speaker_apply();
    audio_input_reset();
    app_frame_ms = DRAW_MS;
    clock_app_stopped();
    files_app_stopped();
    leds_off();
    worker_discard();
    copy_settle();
}

void apps_card_status(void)                   /* the app's own status stays while it runs */
{
    if (app_current) return;
    if (files_mounted()) set_status("CARD OK");
    else if (!sd_present()) set_status("NO CARD");
    else if (mount_result == FR_NO_FILESYSTEM) set_status("CARD NOT FAT");
    else set_status("CARD ERROR");
}

void apps_mount(void)
{
    mount_result = files_mount();
    if (mount_result == FR_NOT_READY && !sd_present()) set_status("NO CARD");
    else apps_card_status();
}

static const char *load_error(int status)
{
    switch (status) {
    case ENAGA_LOAD_TRUNCATED: return "APP TRUNCATED";
    case ENAGA_LOAD_BAD_MAGIC: return "NOT AN APP";
    case ENAGA_LOAD_BAD_HEADER: return "BAD APP HEADER";
    case ENAGA_LOAD_ABI: return "APP ABI MISMATCH";
    case ENAGA_LOAD_WINDOW: return "APP TOO LARGE";
    case ENAGA_LOAD_CRC: return "APP CRC ERROR";
    case ENAGA_LOAD_ENTRY_FAILED: return "APP ENTRY FAILED";
    default: return "APP LOAD ERROR";
    }
}

static int start_loaded(const enaga_package_header_t *h);

/* A refusal the user can act on, naming the app (its folder, as the menu lists it): before + who + after, in
 * app_status, which the menu shows (design.md "Refusals that name the app"). Long names run off the screen's 21
 * characters, as "... DID NOT START" does. */
static void refuse(const char *before, const char *who, const char *after)
{
    unsigned n = 0, i;
    for (i = 0; before[i] && n + 1 < sizeof app_status; i++) app_status[n++] = before[i];
    for (i = 0; who[i] && n + 1 < sizeof app_status; i++) app_status[n++] = who[i];
    for (i = 0; after[i] && n + 1 < sizeof app_status; i++) app_status[n++] = after[i];
    app_status[n] = 0;
}

/* The package check's refusal of an app on the card, in words for the user: what to do about it. */
static void refuse_package(const char *who, int status, const enaga_package_header_t *h)
{
    switch (status) {
    case ENAGA_LOAD_ABI:
        if (h->abi_version > ENAGA_ABI_VERSION) refuse("", who, " NEEDS NEWER ENAGA");
        else refuse("", who, " NEEDS AN UPDATE");
        break;
    case ENAGA_LOAD_ENTRY_FAILED:             /* its runtime wants a longer host table than this Enaga's */
        refuse("", who, " NEEDS NEWER ENAGA"); break;
    case ENAGA_LOAD_WINDOW: refuse("", who, " TOO LARGE"); break;
    default: refuse("REINSTALL ", who, ""); break;            /* truncated, damaged, not an app */
    }
}

/* 0 = running; -2 = refused before any of its code ran (no file, a short or foreign header, the wrong ABI): the boot
 * record must not blame it as a start-up failure; -1 = it failed in its CRC, constructors or init(). `who` names it
 * in a refusal. */
static int load_path(const char *path, const char *who)
{
    FIL file;
    UINT got;
    enaga_package_header_t header;
    int status;
    u32 done;
    if (f_open(&file, path, FA_READ) != FR_OK) { refuse("", who, " MISSING"); return -2; }
    if (f_read(&file, &header, sizeof header, &got) != FR_OK || got != sizeof header) {
        f_close(&file); refuse_package(who, ENAGA_LOAD_TRUNCATED, &header); return -2;
    }
    status = enaga_package_check(&header, (u32)f_size(&file));
    if (status != ENAGA_LOAD_OK) { f_close(&file); refuse_package(who, status, &header); return -2; }
    for (done = 0; done < header.load_size; done += got) {   /* straight into the app window */
        u32 chunk = header.load_size - done > 0x8000u ? 0x8000u : header.load_size - done;
        if (f_read(&file, (u8 *)header.load_address + done, chunk, &got) != FR_OK || got != chunk) {
            f_close(&file); refuse_package(who, ENAGA_LOAD_TRUNCATED, &header); return -2;
        }
        watchdog_feed();
    }
    f_close(&file);
    return start_loaded(&header);
}

/* The package's payload is in the app window: check its CRC, zero .bss, run its constructors and init(). */
static int start_loaded(const enaga_package_header_t *h)
{
    const enaga_app_t *loaded = 0;
    int status, init_failed;
    enaga_package_header_t header = *h;
    copy_text(app_name, sizeof app_name, header.name);
    crash_reason[0] = 0;
    crash_pc = crash_efr = crash_ierr = 0;
    {
        u32 heap = (header.load_address + header.load_size + header.bss_size + 4095u) & ~4095u;
        app_host.heap = (void *)heap;
        app_host.heap_size = heap < ENAGA_APP_LIMIT ? ENAGA_APP_LIMIT - heap : 0;
    }
    app_menu_request = 0;                     /* before the app runs: init() may ask for the menu or stay awake */
    app_keep_on = 0;
    enaga_loader_progress = watchdog_feed;    /* the CRC and .bss of a large package take seconds */
    status = enaga_package_start(&header, &app_host, cache_sync, &loaded);   /* runs the app's constructors */
    init_failed = status == ENAGA_LOAD_OK && loaded->init && loaded->init(loaded->context) != 0;
    app_busy = 0;
    if (status != ENAGA_LOAD_OK || init_failed) {   /* files, input, clock and LEDs the app took while starting */
        release_app_state();
        if (!app_folder[0]) set_status(init_failed ? "APP INIT FAILED" : load_error(status));   /* from the computer */
        else if (init_failed) refuse("", app_folder, " FAILED TO START");
        else refuse_package(app_folder, status, &header);
        return -1;
    }
    app_current = loaded;
    audio_set_callback(loaded->audio, loaded->context);
    set_status("APP RUNNING");
    log_line(app_name);
    return 0;
}

static void recover(const char *folder);

/* The installed apps: folders under /ENAGA/APPS (each should hold APP.ENA), in directory order. */
int apps_scan(char (*names)[APPS_FOLDER], int max)
{
    DIR dir;
    FILINFO info;
    int count = 0;
    unsigned i;
    if (!files_mounted() || f_opendir(&dir, APPS_DIR) != FR_OK) return -1;
    while (f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
        if (!(info.fattrib & AM_DIR) || info.fname[0] == '.') continue;
        for (i = 0; info.fname[i] && i < APPS_FOLDER; i++) {}
        if (i == APPS_FOLDER) continue;       /* a name too long to keep is left out */
        if (count < max) {                    /* past max, only counted */
            for (i = 0; info.fname[i]; i++) names[count][i] = info.fname[i];
            names[count][i] = 0;
            recover(names[count]);
        }
        count++;
    }
    f_closedir(&dir);
    return count;
}

/* The boot record, /ENAGA/LAST.TXT: the last app's folder, then STARTING until it has run APPS_SETTLED_MS (or is
 * stopped sooner, by a switch or a power-off: it didn't fail), then RUNNING; REFUSED if the load stopped before any of its code ran (unit session 18: an app built for another ABI
 * left STARTING, and the menu blamed it at every boot instead of saying APP ABI MISMATCH). An app that never got to RUNNING failed at start-up and is not loaded at the next boot (design.md
 * "Boot and app switching"). */
#define RECORD "/ENAGA/LAST.TXT"
#define APPS_SETTLED_MS 2000u
char app_folder[APPS_FOLDER];
static int settled;
static u32 started_ms;

static void record(const char *folder, const char *state)
{
    static FIL f;
    UINT put;
    char text[APPS_FOLDER + 16];
    unsigned n = 0, i;
    for (i = 0; folder[i]; i++) text[n++] = folder[i];
    text[n++] = '\n';
    for (i = 0; state[i]; i++) text[n++] = state[i];
    text[n++] = '\n';
    if (f_open(&f, RECORD, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return;
    f_write(&f, text, n, &put);
    f_close(&f);
}

static int read_record(char folder[APPS_FOLDER], int *starting)   /* 0 = a record was read */
{
    static FIL f;
    char text[APPS_FOLDER + 16];
    UINT got;
    unsigned i, n;
    if (f_open(&f, RECORD, FA_READ) != FR_OK) return -1;
    if (f_read(&f, text, sizeof text - 1, &got) != FR_OK) got = 0;
    f_close(&f);
    text[got] = 0;
    for (n = 0; n < got && text[n] != '\n' && n < APPS_FOLDER - 1; n++) folder[n] = text[n];
    folder[n] = 0;
    if (!n || n == got || text[n] != '\n') return -1;
    for (i = 0; "STARTING"[i] && text[n + 1 + i] == "STARTING"[i]; i++) {}
    *starting = "STARTING"[i] == 0;
    return 0;
}

static void package_path(char *path, const char *folder)     /* /ENAGA/APPS/<folder>/APP.ENA */
{
    unsigned n = 0, i;
    for (i = 0; APPS_DIR[i]; i++) path[n++] = APPS_DIR[i];
    path[n++] = '/';
    for (i = 0; folder[i]; i++) path[n++] = folder[i];
    for (i = 0; "/APP.ENA"[i]; i++) path[n++] = "/APP.ENA"[i];
    path[n] = 0;
}

/* The package's display name, and its icon when it has one (*has_icon 1; ENAGA_PACKAGE_ICON). 0 = the name was read. */
int apps_title(const char *folder, char title[ENAGA_NAME_BYTES], u8 icon[ENAGA_ICON_BYTES], int *has_icon)
{
    static FIL f;
    char path[APPS_FOLDER + 24];
    enaga_package_header_t header;
    UINT got, got2;
    unsigned i;
    *has_icon = 0;
    package_path(path, folder);
    if (f_open(&f, path, FA_READ) != FR_OK) return -1;
    if (f_read(&f, &header, sizeof header, &got) != FR_OK) got = 0;
    if (got == sizeof header && header.magic == ENAGA_PACKAGE_MAGIC && (header.flags & ENAGA_PACKAGE_ICON) &&
        f_lseek(&f, (FSIZE_t)header.header_size + header.load_size) == FR_OK &&
        f_read(&f, icon, ENAGA_ICON_BYTES, &got2) == FR_OK && got2 == ENAGA_ICON_BYTES)
        *has_icon = 1;
    f_close(&f);
    if (got != sizeof header || header.magic != ENAGA_PACKAGE_MAGIC) return -1;
    for (i = 0; i + 1 < ENAGA_NAME_BYTES && header.name[i]; i++) title[i] = header.name[i];
    title[i] = 0;
    return 0;
}

/* The package in /ENAGA/APPS/<folder>: its payload's CRC-32 (the header's, so which build it is) and its name; 0, or
 * -1 if it has no package header there. For the debug port's APPS (the Apps page's update notices). */
int apps_package(const char *folder, u32 *crc, char title[ENAGA_NAME_BYTES])
{
    static FIL f;
    char path[APPS_FOLDER + 24];
    enaga_package_header_t header;
    UINT got;
    unsigned i;
    package_path(path, folder);
    if (f_open(&f, path, FA_READ) != FR_OK) return -1;
    if (f_read(&f, &header, sizeof header, &got) != FR_OK) got = 0;
    f_close(&f);
    if (got != sizeof header || header.magic != ENAGA_PACKAGE_MAGIC) return -1;
    *crc = header.crc32;
    for (i = 0; i + 1 < ENAGA_NAME_BYTES && header.name[i]; i++) title[i] = header.name[i];
    title[i] = 0;
    return 0;
}

/* An install cut short between its two renames (install_received: a power cut) leaves APP.OLD and no APP.ENA:
 * the old package goes back. */
static void recover(const char *folder)
{
    char path[APPS_FOLDER + 24], old[APPS_FOLDER + 24];
    unsigned i;
    package_path(path, folder);
    if (f_stat(path, 0) == FR_OK) return;
    for (i = 0; path[i]; i++) old[i] = path[i];
    old[i - 3] = 'O'; old[i - 2] = 'L'; old[i - 1] = 'D'; old[i] = 0;
    f_rename(old, path);
}

static int installed(const char *folder)
{
    char path[APPS_FOLDER + 24];
    package_path(path, folder);
    return f_stat(path, 0) == FR_OK;
}

/* Stops the app running (if any) and starts /ENAGA/APPS/<folder>/APP.ENA; 0 = running. If the old app fails in
 * stop() (or overruns APPS_STOP_MS) it is dropped, which leaves for the kernel loop: apps_service then finishes
 * the switch from `apps_next`. */
static char apps_next[APPS_FOLDER];

int apps_start(const char *folder)
{
    char path[APPS_FOLDER + 24];
    if (!files_mounted()) return -1;
    recover(folder);
    package_path(path, folder);
    if (f_stat(path, 0) != FR_OK) { refuse("", folder, " MISSING"); return -1; }
    copy_text(apps_next, sizeof apps_next, folder);
    if (app_current) apps_unload();
    apps_next[0] = 0;
    copy_text(app_folder, sizeof app_folder, folder);
    settled = 0;
    record(folder, "STARTING");
    switch (load_path(path, folder)) {
    case 0: break;
    case -2: record(folder, "REFUSED");       /* never ran: the next boot tries it again and the menu says why */
             /* fall through */
    default: app_folder[0] = 0; return -1;
    }
    started_ms = timer_ms();
    return 0;
}

static volatile int drop_cleanup;            /* set by apps_drop: the input route and clock wait for the main loop */

/* ---- Apps sent from the computer (usb_debug.c's APP_BEGIN, APP_DATA, APP_END) ----
 * The package arrives in order: its header with APP_BEGIN, which unloads the running app and checks the header
 * against the app window, then the rest of the file, the payload straight into the window (as load_path reads it
 * from the card) and the icon aside. APP_END checks the CRC and installs it in /ENAGA/APPS/<folder>/APP.ENA,
 * starts it, or both. The start waits for apps_service, the next pass: an app that fails in init() leaves for the
 * kernel loop, which must not happen in the middle of answering the computer. An app started from RAM keeps no
 * folder and no boot record, so it is not started again at power-on; one installed and run starts from the card,
 * as from the menu. */
static enaga_package_header_t rx_header;
static u32 rx_size, rx_got;                  /* the package's bytes, and how many have come */
static int rx_active;
static u8 rx_icon[ENAGA_ICON_BYTES];
static int received_run;                     /* 1: start rx_header's payload; 2: start rx_folder from the card */
static char rx_folder[APPS_FOLDER];

static void start_received(void)
{
    int from_card = received_run == 2;
    received_run = 0;
    if (from_card) {
        if (apps_start(rx_folder) != 0) return;
    } else {
        app_folder[0] = 0;                    /* no boot record: not again at power-on */
        settled = 1;
        if (start_loaded(&rx_header) != 0) return;
        started_ms = timer_ms();
    }
    if (menu_active) menu_close();
}

void apps_stop_for_files(void)                /* the debug port's FILE_BEGIN (card_files.c): the app's files are written */
{
    if (!app_current) return;
    apps_unload();
    app_folder[0] = 0;
    set_status("RECEIVING FILES");
}

const char *apps_receive_begin(const u8 *header, u32 bytes, u32 size)
{
    int status;
    rx_active = 0;
    received_run = 0;
    if (bytes != sizeof rx_header) return "BAD HEADER";
    for (u32 i = 0; i < bytes; i++) ((u8 *)&rx_header)[i] = header[i];
    status = enaga_package_check(&rx_header, size);
    if (status != ENAGA_LOAD_OK) return load_error(status);
    if (app_current) apps_unload();          /* the app window is written from here */
    app_folder[0] = 0;
    rx_size = size;
    rx_got = sizeof rx_header;
    rx_active = 1;
    set_status("RECEIVING APP");
    return 0;
}

const char *apps_receive_data(u32 offset, const u8 *data, u32 bytes)
{
    u8 *window = (u8 *)rx_header.load_address;
    if (!rx_active) return "NOT RECEIVING";
    if (offset != rx_got || bytes > rx_size - rx_got) return "OUT OF ORDER";
    for (u32 i = 0; i < bytes; i++, rx_got++) {
        u32 at = rx_got - sizeof rx_header;
        if (at < rx_header.load_size) window[at] = data[i];
        else if (at - rx_header.load_size < ENAGA_ICON_BYTES) rx_icon[at - rx_header.load_size] = data[i];
    }
    return 0;
}

static int folder_ok(const char *folder)     /* A-Z, 0-9, _ and -, as the menu shows them */
{
    unsigned i;
    for (i = 0; folder[i]; i++) {
        char c = folder[i];
        if (i >= APPS_FOLDER - 1 || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return i > 0;
}

static int write_all(FIL *f, const u8 *data, u32 bytes)
{
    UINT put;
    for (u32 done = 0; done < bytes; done += put) {
        u32 chunk = bytes - done > 0x8000u ? 0x8000u : bytes - done;
        if (f_write(f, data + done, chunk, &put) != FR_OK || put != chunk) return -1;
        watchdog_feed();
    }
    return 0;
}

/* Written beside as APP.NEW; then the old APP.ENA becomes APP.OLD, APP.NEW becomes APP.ENA, and APP.OLD goes. A
 * rename that fails puts the old one back, and a power cut between the renames is mended by recover(). */
static const char *install_received(const char *folder)
{
    static FIL f;
    char path[APPS_FOLDER + 24], fresh[APPS_FOLDER + 24], old[APPS_FOLDER + 24];
    int had;
    unsigned n = 0, i;
    int failed;
    if (!files_mounted()) return "NO CARD";
    for (i = 0; APPS_DIR[i]; i++) path[n++] = APPS_DIR[i];
    path[n++] = '/';
    for (i = 0; folder[i]; i++) path[n++] = folder[i];
    path[n] = 0;
    f_mkdir(APPS_DIR);
    f_mkdir(path);                            /* there already: fine */
    for (i = 0; i <= n; i++) fresh[i] = path[i];
    for (i = 0; "/APP.NEW"[i]; i++) fresh[n + i] = "/APP.NEW"[i];
    fresh[n + i] = 0;
    for (i = 0; "/APP.ENA"[i]; i++) path[n + i] = "/APP.ENA"[i];
    path[n + i] = 0;
    for (i = 0; "/APP.OLD"[i]; i++) old[n + i] = "/APP.OLD"[i];
    old[n + i] = 0;
    for (i = 0; i < n; i++) old[i] = path[i];
    if (f_open(&f, fresh, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return "WRITE FAILED";
    failed = write_all(&f, (const u8 *)&rx_header, sizeof rx_header) ||
             write_all(&f, (const u8 *)rx_header.load_address, rx_header.load_size) ||
             ((rx_header.flags & ENAGA_PACKAGE_ICON) && write_all(&f, rx_icon, ENAGA_ICON_BYTES));
    if (f_close(&f) != FR_OK || failed) { f_unlink(fresh); return "WRITE FAILED"; }
    recover(folder);                          /* an earlier cut-short install's APP.OLD back first */
    f_unlink(old);
    had = f_rename(path, old) == FR_OK;
    if (f_rename(fresh, path) != FR_OK) {
        if (had) f_rename(old, path);
        f_unlink(fresh);
        return "WRITE FAILED";
    }
    f_unlink(old);
    return 0;
}

const char *apps_receive_end(int install, int run, const char *folder)
{
    const char *error;
    if (!rx_active || rx_got != rx_size) return "INCOMPLETE";
    rx_active = 0;
    if (enaga_crc32((const u8 *)rx_header.load_address, rx_header.load_size) != rx_header.crc32) {
        set_status("APP CRC ERROR");
        return "APP CRC ERROR";
    }
    if (install) {
        if (!folder_ok(folder)) return "BAD FOLDER";
        if ((error = install_received(folder)) != 0) { set_status(error); return error; }
        copy_text(rx_folder, sizeof rx_folder, folder);
    }
    if (run) received_run = install ? 2 : 1;
    else set_status(install ? "APP INSTALLED" : "APP RECEIVED");
    return 0;
}

void apps_service(u32 ms)                     /* each pass: a switch to finish; the boot record once settled */
{
    if (!app_current && !audio_speaker_app) { audio_speaker_app = 1; audio_speaker_apply(); }   /* after a drop */
    if (drop_cleanup) {                       /* files, LEDs and the speaker have their own paths after a drop */
        drop_cleanup = 0;
        copy_settle();
        audio_input_reset();
        app_frame_ms = DRAW_MS;
        clock_app_stopped();
    }
    if (received_run && !app_current && !files_reset_pending) start_received();
    if (apps_next[0] && !app_current && !files_reset_pending) {
        char folder[APPS_FOLDER];
        copy_text(folder, sizeof folder, apps_next);
        apps_next[0] = 0;
        if (apps_start(folder) != 0) menu_open(app_status);
    }
    if (app_current && !settled && (int32_t)(ms - started_ms) >= (int32_t)APPS_SETTLED_MS) {   /* started_ms can be
                                                 later than this pass's ms: the load ran inside the pass */
        settled = 1;
        record(app_folder, "RUNNING");
    }
}

/* Power-on (decision 2): the last app, unless it failed at start-up; else the only one installed; else the menu.
 * Returns 1 when the menu should open, with a message for it in `message` (or empty). */
int apps_boot(int menu_requested, char *message, unsigned size)
{
    static char names[2][APPS_FOLDER];
    char last[APPS_FOLDER];
    int starting = 0, count;
    message[0] = 0;
    if (!files_mounted()) return 0;           /* the status page says why */
    count = apps_scan(names, 2);
    if (count < 0) { set_status("NO /ENAGA/APPS"); return 0; }
    if (count == 0) { set_status("NO APPS"); return 0; }
    if (menu_requested) { copy_text(message, size, "F1 HELD: MENU"); return 1; }
    if (read_record(last, &starting) == 0 && installed(last)) {   /* a record of an app since removed: ignored */
        if (starting) {
            unsigned n = 0, i;
            for (i = 0; last[i] && n + 1 < size; i++) message[n++] = last[i];
            for (i = 0; " DID NOT START"[i] && n + 1 < size; i++) message[n++] = " DID NOT START"[i];
            message[n] = 0;
            return 1;                          /* until an app chosen from the menu runs APPS_SETTLED_MS */
        }
        if (apps_start(last) == 0) return 0;
        copy_text(message, size, app_status);  /* why it did not load (gone, damaged): the menu */
        return 1;
    }
    if (count == 1) return apps_start(names[0]) == 0 ? 0 : 1;
    return 1;
}

/* Stopping an app: its sound fades out, then stop() has APPS_STOP_MS (watchdog.c checks it; a stop that saves to
 * the card keeps feeding the watchdog, so the main loop's limit alone would not end it). */
volatile int app_stopping;
volatile u32 app_stop_start;

void apps_unload(void)
{
    const enaga_app_t *a = app_current;
    if (a) audio_fade_out();
    audio_set_callback(0, 0);
    if (a && worker_running()) {              /* its background job first: yield returns 0, 0.5 s to return */
        app_busy = 1;
        worker_wind_up();
        app_busy = 0;
    }
    app_current = 0;
    if (a && a->stop) {
        app_current = a;                      /* stop() may still use the file service */
        app_busy = 1;
        app_stop_start = app_call_start = tsc_read();
        app_stopping = 1;
        a->stop(a->context);
        app_stopping = 0;
        app_busy = 0;
        app_current = 0;
    }
    if (a && app_folder[0] && !settled) {     /* stopped, not failed, before it settled (an app sent over USB soon
                                                 after it, unit session 19): not blamed at the next boot */
        settled = 1;
        record(app_folder, "RUNNING");
    }
    app_name[0] = 0;                          /* STATUS's APP: nothing runs now (unit session 19: a refused app
                                                 left the one before it named) */
    release_app_state();
}

void apps_event(const enaga_event_t *event)
{
    if (app_current && app_current->event) APP_CALL(app_current->event(app_current->context, event));
}

void apps_sysex(int port, const u8 *data, u32 bytes, u32 flags)   /* only to an app whose table has the callback */
{
    const enaga_app_t *a = app_current;
    if (a && a->size >= sizeof(enaga_app_t) && a->midi_sysex) APP_CALL(a->midi_sysex(a->context, (u32)port, data, bytes, flags));
}

/* An app called fatal() (or failed in a way the runtime caught, or the watchdog found it hung): drop it and
 * continue in the kernel loop on a fresh stack. From interrupt context (the audio callback, the watchdog) this
 * leaves through IRP. Whatever the main context
 * was doing is abandoned (a FatFs operation in progress is not completed). */
void apps_drop(const char *reason)           /* the app failed: forget it without calling it again */
{
    u32 gie = irq_global_disable();
    audio_silence_now();                      /* also clears the callback */
    app_current = 0;
    app_busy = 0;
    app_calling = 0;
    app_stopping = 0;
    app_keep_on = 0;
    worker_discard();
    if (card_executing) card_discard();       /* dropped on the card's stack: its round goes with it (card.c) */
    copy_forget();                            /* the one in flight ends on its own; drop_cleanup waits for it */
    files_reset_pending = 1;                  /* the main loop drops its files and remounts (files.c) */
    drop_cleanup = 1;
    if (gie) irq_global_enable();
    copy_text(crash_reason, sizeof crash_reason, reason[0] ? reason : "NO REASON");   /* fatal(""): still a crash */
    set_status("APP STOPPED");
    log_line("FATAL");
    log_line(reason);
}

void apps_fatal(const char *reason)
{
    apps_drop(reason);
    if (irq_active) {
        irq_unwind();
        irq_resume_at(kernel_loop, KERNEL_SP);
    }
    restart_at(kernel_loop, KERNEL_SP);
}
