/* Enaga kernel interfaces. The HAL (hal.h) is polled; the kernel adds interrupts, the audio engine,
 * the app host and the main loop. */
#ifndef KERNEL_H
#define KERNEL_H
#include "hal.h"
#include <enaga/abi.h>

#ifndef ENAGA_VERSION                        /* ENAGA_VERSION and ENAGA_BCD_DEVICE: firmware/build.py VERSION */
#error "build with firmware/build.py, which defines ENAGA_VERSION"
#endif
#ifndef ENAGA_BUILD
#define ENAGA_BUILD "unknown"                /* the commit it was built from (firmware/build.py build_id) */
#endif

/* start.s */
extern char vectors[];
void irq_set_istp(u32 table);
void irq_enable_mask(u32 mask);
void irq_global_enable(void);
u32  irq_global_disable(void);                 /* returns the previous GIE bit */
void irq_resume_at(void (*fn)(void), u32 sp);  /* from interrupt context, continue at fn (never returns) */
void restart_at(void (*fn)(void), u32 sp);     /* main context: continue at fn on a fresh stack */
void irq_nest_begin(u32 saved[3], u32 mask);   /* in a handler: let the interrupts in mask nest (keeps IRP, ITSR, IER) */
void irq_nest_end(const u32 saved[3]);         /* GIE off and IRP, ITSR, IER as they were */
extern char _stack_top[];
#define KERNEL_SP (((u32)_stack_top - 8) & ~7u)   /* a fresh kernel stack: *SP must lie inside it */

/* irq.c */
#define IRQ_WATCHDOG 4                        /* CPU interrupt 4 <- event 4, T64P0_TINT12 (the highest maskable priority) */
#define IRQ_UART1 6                           /* CPU interrupt 6 <- event 46, UART1_INT (the panel MCU's bytes) */
#define IRQ_UART0 7                           /* CPU interrupt 7 <- event 38, UART0_INT (MIDI DIN) */
#define IRQ_GPIO7 9                           /* CPU interrupt 9 <- event 72, GPIO_B7INT (SYNC IN) */
#define IRQ_AUDIO 8                           /* CPU interrupt 8 <- event 8, EDMA3_0_CC0_INT1 (shadow region 1) */
#define IRQ_PROFILE 5                         /* CPU interrupt 5 <- event 86, T64P3_TINTALL (the PC sampler, profile.c) */

/* The PC sampler (profile.c), started and read from the debug port */
#define PROFILE_SAMPLES 8192u
#define PROFILE_MIN_US  50u
#define PROFILE_MAX_US  16383u
extern u32 profile_samples[PROFILE_SAMPLES];
extern volatile u32 profile_count;
extern volatile int profile_running;
extern u32 profile_interval_us;
void profile_start(u32 interval_us);
void profile_stop(void);
void profile_isr(void);
void irq_init(void);
void irq_enable(u32 mask);                    /* IER |= mask, remembered for irq_unwind */
void irq_event_clear(u32 event);              /* EVTCLR: the event's flag */
void irq_exception_route(u32 event, int on);  /* EXPMASK: the event to the CPU's exception input, or not */
extern volatile int irq_active;               /* handlers running: 2 while the watchdog has nested into audio */
void enaga_irq(unsigned number);
void irq_unwind(void);                        /* before leaving interrupt context abnormally: GIE off, no handler
                                                 active, every enabled interrupt unmasked, audio rearmed */

/* audio.c: McASP0 + EDMA ring, one interrupt per block, the app's callback in interrupt context */
#define AUDIO_FRAMES ENAGA_BLOCK_FRAMES
#define AUDIO_BUDGET_CYCLES (AUDIO_FRAMES * (372000000u / ENAGA_SAMPLE_RATE))   /* 496,000 at 64 frames */
typedef void (*audio_callback_t)(void *context, const float *in, float *out, uint32_t frames);   /* ABI type */
int  audio_init(void);                        /* 0 = running; else -stage: -2 EDMA PSC, -3 McASP PSC, -4 codec, -5 McASP start */
void audio_isr(void);
void audio_set_callback(audio_callback_t callback, void *context);   /* 0 = silence; safe from main context */
void audio_mute(void);                        /* power-off order: silence, DAC mute, output mute */
void audio_fade_out(void);                    /* main context: ramp the output to silence (about 11 ms) */
extern volatile float audio_volume;           /* output gain, 0-1 (the VOLUME setting) */
extern int audio_speaker_setting, audio_speaker_app;   /* SPEAKER setting ON; the app has not muted it */
void audio_speaker_apply(void);               /* main context: GP2[8] from the two above, with a fade */
/* device.c: which device of the family, from the bootloader left in DDR */
extern u32 device_id;
extern const char *device_name;
void device_detect(void);

int  audio_headphones(void);                  /* 1 while headphones are plugged in (GP3[8]) */
int  audio_input(unsigned source, unsigned level);   /* enaga_input_source / _level: 0, -1 invalid, -2 codec; main */
void clock_init(void);                        /* SYNC pins and the bank 7 interrupt */
void clock_block(void);                       /* audio interrupt, before the app's callback */
void clock_gpio_isr(void);
void clock_midi_byte(u8 byte);                /* UART0's interrupt, every received byte */
void clock_usb_midi_byte(u8 byte);            /* main loop: every received USB MIDI byte */
int  clock_poll(void);                        /* main loop: transport events to the app */
int  clock_control(u32 command, int value);
void clock_state(enaga_clock_state_t *state);
u32  clock_ticks(enaga_clock_tick_t *out, u32 max);
void clock_source_changed(void);
void clock_sync_polarity_changed(void);
void clock_app_stopped(void);
extern int clock_source_setting, clock_out_setting, sync_out_setting, sync_in_polarity_setting, sync_out_polarity_setting;
int  midi_poll(u32 ms);
void midi_usb_byte(u8 byte, u32 ms);          /* usb.c: one received USB MIDI byte */
int  midi_out_bytes(u32 ports, const u8 *data, u32 bytes);   /* 0 = the MIDI OUT routing; all or nothing, but a stalled USB host is skipped */
extern int midi_in_setting, midi_out_setting; /* enaga_midi_port bits */
/* usb.c */
void usb_init(void);
void usb_isr(void);
int  usb_poll(u32 ms);                        /* main loop: returns the MIDI bytes received */
int  usb_configured(void);                    /* a host has configured the device */
int  usb_speed_high(void);                    /* configured at high speed */
void usb_set_high_speed(int on);              /* the USB SPEED setting: reconnects if it changed after usb_init */
u32  usb_midi_tx_free(void);
int  usb_midi_stalled(void);                   /* the host has stopped taking MIDI out */
int  usb_midi_send(const u8 *data, u32 bytes);
void usb_audio_read(float *in, u32 frames);   /* audio interrupt: the computer's audio (ENAGA_INPUT_USB) */
void usb_audio_unread(void);                  /* audio interrupt, each block it is not read: drop what piles up */
void usb_audio_write(const float *out, u32 frames);   /* audio interrupt: the app's output to the computer */
void usb_audio_send(u32 out, const float *stereo, u32 frames);   /* the app's callback: Out 1-8 (enaga::usb::send) */
int  usb_audio_outputs(void);                 /* ENAGA_USB_OUTPUTS while recorded at high speed, else 0 */
extern u32 usb_audio_write_cycles, usb_audio_write_peak, usb_audio_load_cycles, usb_audio_load_peak;
int  usb_audio_out_streaming(void);
int  usb_audio_in_streaming(void);
extern u32 usb_audio_out_packets, usb_audio_out_overruns, usb_audio_out_underruns;
extern u32 usb_audio_in_packets, usb_audio_in_late, usb_audio_in_underruns;
extern u32 usb_audio_in_skipped, usb_audio_in_starved, usb_audio_write_gap_us, usb_audio_starved_at[5];
extern u32 usb_audio_in_sizes[2][3], usb_audio_in_long_runs[2], usb_audio_in_long_max[2], usb_audio_in_missed[2];
extern float usb_audio_out_ratio;
void usb_drive_share(int on);                 /* USB DRIVE: the SD card shown to the computer, or not */
int  usb_drive_sharing(void);
void usb_drive_card_changed(int ready);       /* while shared: a card left (0) or arrived initialised (1) */
int  usb_drive_ejected(void);                 /* the computer ejected it */
extern u32 usb_drive_read_sectors, usb_drive_written_sectors, usb_drive_errors;
extern u32 usb_drive_calls[2], usb_drive_sd_us[2], usb_drive_gap_us[2];   /* where a copy's time goes (usb.c) */
extern u32 usb_drive_ahead[2];                /* chunks read ahead [0], written behind [1] (usb.c) */
extern volatile uint32_t enaga_musb_in_packets[5], enaga_musb_in_wait_us[5];   /* per endpoint (musb_enaga.h) */
extern volatile uint32_t enaga_musb_out_packets[5], enaga_musb_out_gap_us[5];
extern volatile uint32_t enaga_musb_in_empty[5], enaga_musb_in_queued[5], enaga_musb_out_backlog[5], enaga_musb_out_alone[5];
extern u32 usb_isr_count, usb_isr_us, usb_isr_max_us;   /* the USB interrupt handler, from USB DRIVE's opening */
extern volatile uint32_t enaga_musb_tx_busy;   /* dcd_musb.c: TX interrupts that found the FIFO still full */
extern u32 usb_tx_lost;                        /* MIDI out bytes dropped: the queue was full */
void usb_debug_byte(u8 byte);                  /* the debug port (usb_debug.c): a byte from the computer, cable 1 */
void usb_debug_poll(void);                     /* main loop: what the debug port has to send */
extern u32 usb_debug_requests, usb_debug_messages;
/* Remote input (main.c): keys, knobs and pads pressed from the debug port, delivered as the unit's own are. */
#define REMOTE_POWER ENAGA_KEY_COUNT          /* remote_key's id for POWER: only while F1 is down (the menu) */
int  remote_key(int key, int down);           /* -1 refused */
void remote_turn(int encoder, int detents);
int  remote_pad(int pad, int velocity);       /* velocity 1-127 a press, 0 the release; -1 refused */
int  remote_pressure(int pad, int pressure);  /* -1 if the pad is not held from the debug port */
void remote_release(void);                    /* let go of everything held from the debug port */
extern int remote_active;                     /* remote input in use: a mark on the screen */
/* The unit's own input (main.c), for the debug port's INPUT: keys held (bit n: enaga_key n; REMOTE_POWER's bit:
 * POWER) and pads held (bit n: pad n), as read from the panel, without what the debug port holds. */
u64  unit_keys_held(void);
u32  unit_pads_held(void);
extern u32 kernel_drawn;                      /* kernel_passes when the last frame was drawn */
#define IRQ_USB0 10                           /* CPU interrupt 10 <- event 19, USB0_INT */                       /* main loop: parse MIDI input; returns the bytes taken */
int  midi_send(u32 ports, const u8 *data, u32 bytes);   /* an app's midi_send (enaga_host_t) */
extern int midi_channel_setting, midi_thru;   /* MIDI CH 0-15, MIDI THRU */
extern u32 midi_messages_in, midi_messages_out, midi_sysex_in, midi_dropped_out;
void apps_sysex(int port, const u8 *data, u32 bytes, u32 flags);
int  audio_input_gain(unsigned half_db);      /* on top of the route's, 0-119: 0, -1 invalid, -2 codec; main */
void audio_input_reset(void);                 /* back to LINE_STEREO, NORMAL (between apps) */
void audio_silence_now(void);                 /* zero the transmit ring at once (crash paths) */
void audio_irq_rearm(void);                   /* re-evaluate the EDMA interrupt (after leaving the ISR abnormally) */
void audio_check(void);                       /* watchdog tick: restart the McASP's transmitter if it stopped */
extern volatile u32 audio_blocks, audio_overruns, audio_cycles_last, audio_cycles_peak, audio_restarts;
extern volatile u32 audio_cycles_smooth, audio_cycles_window, audio_overruns_base;
extern volatile int audio_in_callback;        /* the app's callback is running, since audio_callback_start (TSC) */
extern volatile u32 audio_callback_start;
extern int audio_status, audio_codec_errors;

/* apps.c: find, load, host and unload apps */
extern const enaga_app_t *app_current;
extern volatile int app_busy;                 /* Enaga is running the app's start-up (constructors, init) or stop */
extern volatile int app_calling;              /* main context: inside a call to the app (update, draw, events, SysEx,
                                                 file callbacks), host functions it calls included (exception.c) */
extern volatile u32 app_call_start;           /* when the outermost call to the app (or its start-up or stop) began */
#define APP_CALL(call) do { int was_ = app_calling; if (!was_) app_call_start = tsc_read(); app_calling = 1; call; \
                            app_calling = was_; } while (0)
extern enaga_host_t app_host;                 /* the table every app receives */
extern char app_status[32];
extern char app_name[ENAGA_NAME_BYTES];
void apps_mount(void);                        /* mounts the card; app_status says what happened */
void apps_card_status(void);                  /* app_status from the card's state after files mounted it or not */
#define APPS_FOLDER 32                       /* bytes for an app's folder name under /ENAGA/APPS, with the NUL */
int  apps_scan(char (*names)[APPS_FOLDER], int max);   /* the installed apps' folders, the first max kept; how many
                                                          there are, or -1: no /ENAGA/APPS */
int  apps_start(const char *folder);          /* stops the running app, starts /ENAGA/APPS/<folder>; 0 = running */
int  apps_title(const char *folder, char title[ENAGA_NAME_BYTES], u8 icon[ENAGA_ICON_BYTES], int *has_icon);   /* name (0 = read) and icon */
int  apps_package(const char *folder, u32 *crc, char title[ENAGA_NAME_BYTES]);   /* its build's CRC and name; 0 = read */
int  apps_boot(int menu_requested, char *message, unsigned size);   /* the boot policy; 1 = open the menu */
void apps_service(u32 ms);                    /* each pass: the boot record once the app has settled */
extern char app_folder[APPS_FOLDER];          /* the running (or last started) app's folder */
/* The app's background worker (worker.c) */
int32_t worker_start(void (*fn)(void *), void *user);   /* the host table's entries */
int32_t worker_yield(void);
int32_t worker_running(void);
void worker_slice(void);                      /* main loop: run the job for a slice, where the pass would sleep */
void worker_wind_up(void);                    /* apps_unload: give the job WORKER_WIND_UP_MS to return, then drop it */
void worker_discard(void);                    /* forget the job (the app stopped or was dropped) */
extern volatile int worker_executing;
/* Background copies (copy.c) */
int32_t copy_start(void *dst, const void *src, uint32_t bytes);   /* the host table's entries */
int32_t copy_done(int32_t copy);
void copy_tick(void);                         /* audio interrupt: start the next copy when one has finished */
void copy_forget(void);                       /* any context: drop the copies waiting (the app is gone) */
void copy_settle(void);                       /* main context: drop those waiting, wait for the one in flight */
extern u32 worker_slices;

/* The card's own context (card.c): files.c's card work on a stack of its own, giving way at the card's waits. */
int card_resume(u32 ticks);                   /* files_service: continue or start a round; 1 when it ended */
int card_busy(void);                          /* a round is in the middle of its work */
void card_quiesce(void);                      /* the round in progress to its end, at once (before other card use) */
void card_discard(void);                      /* apps_drop in the card context: the round forgotten */
void card_wait(void);                         /* sd_wait_hook */
void files_card_round(void);                  /* files.c: one round, on the card's stack */
extern volatile int card_executing;
extern u32 card_pauses;
extern u64 card_run_ticks, card_paused_ticks, card_away_ticks;   /* STATUS CARD_TIME */

extern int menu_active;                       /* the Enaga menu (menu.c) has the screen and inputs */
extern int menu_status;                       /* ... and shows the status page */
void menu_open(const char *message);          /* message: a line under the title, or 0 */
void menu_close(void);                        /* back to the running app (none: stays) */
void menu_event(const enaga_event_t *event);
void menu_draw(void);
extern int status_scroll;                      /* STATUS: log lines back from the newest (UP / DOWN, VALUE) */
void files_log_card(void);                     /* the card's CSD and size, to the log (USB DRIVE logs them) */
/* The Enaga screens' frame, as apps' <enaga/ui.hpp> draws it: a title with a rule under it, key hints on the
 * bottom line (row 0) or the rows above it, a lit bar behind a list's current line. */
void ui_title(const char *title);
void ui_hint(const char *text, int row);
void ui_cursor_bar(int y, int h);
void menu_service(u32 ms);                    /* main loop: the USB DRIVE page's end */
extern int menu_drive;                        /* the USB DRIVE page is open: the card is the computer's */
/* stock.c: STOCK FIRMWARE, the original firmware from the menu and back */
void stock_boot(void);                        /* main, early: stop a hand-over's PRUs, keep the bootloader's copy */
void stock_log(void);                         /* main: "BACK FROM STOCK FIRMWARE" after a return */
int  stock_available(void);                   /* the menu shows the line (SmplTrek only) */
void stock_open(void);                        /* the page: stops the app; the file is read by stock_service */
void stock_service(void);                     /* main loop, while the page is open */
int  stock_event(const enaga_event_t *event); /* 1: the page closed */
void stock_close(void);
void stock_draw(void);
int  stock_ready(void);                       /* the page is open and the file checked: POWER starts it */
void stock_start(void) __attribute__((noreturn));
/* power.c: the battery level and the switch-off when it is empty */
void battery_reading(unsigned raw);           /* panel channel 15, as it arrives */
int  battery_poll(u32 ms);                    /* main loop: 1 when empty long enough to switch off */
int  battery_level(void);                     /* 0-4 (4 full) on batteries, -1 on USB or adapter power */
int  battery_seconds_left(u32 ms);            /* while empty: seconds until the switch-off, else -1 */
void battery_type_changed(void);
extern int battery_type_setting;              /* BATTERY: 0 ALKALINE, 1 NiMH, 2 LITHIUM */
extern u32 battery_sample_ms, battery_empty_ms, battery_average;
/* settings.c: Enaga's settings, /ENAGA/SETTINGS.TXT, and the menu's SETTINGS page */
void settings_load(void);                     /* read and apply (defaults without a card or file) */
void settings_open(void);
int  settings_event(const enaga_event_t *event);   /* 1: the page closed (saved if changed) */
void settings_commit(void);                   /* save if anything changed since the last save */
void settings_draw(void);
extern u32 pad_press_level, pad_release_level;    /* the PADS setting */
extern u32 settings_auto_off_ms;              /* the AUTO OFF setting; 0 = never */
void apps_unload(void);                       /* fades the sound, calls stop() (APPS_STOP_MS at most) */
/* An app sent from the computer (usb_debug.c): each returns 0, or why not, in a few words */
const char *apps_receive_begin(const u8 *header, u32 bytes, u32 size);
const char *apps_receive_data(u32 offset, const u8 *data, u32 bytes);
const char *apps_receive_end(int install, int run, const char *folder);
/* Data files from the computer, under /ENAGA/DATA/<folder>/ (card_files.c; the debug port's FILE commands) */
void apps_stop_for_files(void);                              /* the running app stopped first */
int card_file_info(const char *path, u32 *size);             /* 1 there (size set), 0 not, < 0 refused */
const char *card_file_begin(const char *path, u32 size, u32 crc);
const char *card_file_data(u32 offset, const u8 *data, u32 bytes);
u32 card_file_next(void);
const char *card_file_end(void);
#define APPS_STOP_MS 3000u
extern volatile int app_stopping;             /* the app's stop() is running, since app_stop_start (TSC) */
extern volatile u32 app_stop_start;
extern volatile int app_menu_request;         /* the app called open_menu */
extern int app_keep_on;                       /* the app asked not to be switched off when idle (set_busy) */
void apps_event(const enaga_event_t *event);
void apps_drop(const char *reason);           /* forget a failed app; returns */
void apps_fatal(const char *reason);          /* never returns */

/* The file service (files.c; the app's view in abi.h). */
void files_init(void);
int  files_mount(void);                        /* FR_OK or the FatFs error */
int  files_mounted(void);
int  files_service(u32 ms);                    /* each main-loop pass; non-zero while work remains */
void files_write_probe(void);                /* /ENAGA/SDTEST.BIN: the SD write sequences (files.c) */
void files_app_stopped(void);                  /* main context, after the app's stop() */
void files_release(void);                      /* unmount the card (USB DRIVE); apps_mount takes it back */
extern volatile int files_reset_pending;      /* set when an app is dropped: the next pass resets and remounts */
extern u32 files_requests_done;
int32_t files_open(const char *path, uint32_t mode);
int32_t files_close(int32_t file);
int32_t files_size(int32_t file);
int32_t files_seek(int32_t file, uint32_t position);
int32_t files_info(const char *path, enaga_file_info_t *info);
int32_t files_remove(const char *path);
int32_t files_rename(const char *from, const char *to);
int files_streams_low(void);                  /* a stream with less than half its ring left */
#define DRAW_MS (1000u / ENAGA_FRAME_RATE)    /* between draws, unless the app asks for more */
extern u32 app_frame_ms;                      /* what it asked for (apps.c) */
int32_t files_make_folder(const char *path);
int32_t files_read_all(const char *path, void *buffer, uint32_t max);
int32_t files_save(const char *path, const void *data, uint32_t bytes);
int32_t files_read(int32_t file, void *buffer, uint32_t bytes, enaga_file_done_t done, void *user);
int32_t files_write(int32_t file, const void *data, uint32_t bytes, enaga_file_done_t done, void *user);
int32_t files_load(const char *path, void *buffer, uint32_t max, enaga_file_done_t done, void *user);
int32_t files_list(const char *path, enaga_file_entry_t entry, enaga_file_done_t done, void *user);
const char *files_data_folder(void);
int32_t files_stream_open(const char *path, uint32_t offset, void *ring, uint32_t ring_bytes);
int32_t files_stream_create(const char *path, uint32_t reserve, void *ring, uint32_t ring_bytes);
uint32_t files_stream_read(int32_t stream, void *out, uint32_t bytes);
uint32_t files_stream_write(int32_t stream, const void *data, uint32_t bytes);
int32_t files_stream_status(int32_t stream, enaga_stream_status_t *status);
int32_t files_stream_close(int32_t stream, const void *header, uint32_t header_bytes);
int32_t files_stream_seek(int32_t id, uint32_t offset);
int32_t files_space(uint32_t *free_kib, uint32_t *total_kib);
extern u32 space_count_ms, space_counts;
extern u32 map_count, map_us, map_max_us;      /* STATUS CARD_MAP */
extern char crash_reason[48];

/* leds.c: panel LEDs by enaga_led, cached per address so only changes are sent */
void leds_set(unsigned led, unsigned red, unsigned green, unsigned blue);   /* main context; ignored in interrupts */
void leds_forget(void);                       /* the panel's state is unknown: the next write of each LED is sent */
void leds_off(void);

/* log.c: Enaga's log, also read by the emulator tests */
#define LOG_LINES 32
#define LOG_WIDTH 40
extern char log_lines[LOG_LINES][LOG_WIDTH];
extern u32 log_count;                         /* lines ever logged; the newest is log_lines[(log_count-1) % LOG_LINES] */
void log_line(const char *text);

/* exception.c: CPU exceptions (start.s nmi_entry). In app code (the app window) the app is dropped as with
 * fatal(); anywhere else Enaga shows the kernel crash screen and waits for the power key. */
extern u32 exception_record[6];               /* NRP, EFR, IERR, NTSR, SP, B3 at the exception */
extern u32 crash_pc, crash_efr, crash_ierr;   /* the last exception that dropped an app (0 if none) */
extern int kernel_crashed;
void exceptions_enable(void);
void exception_resume(void (*fn)(void), u32 sp);
void enaga_exception(void);
void kernel_crash(const char *reason);         /* never returns */
/* For the watchdog's crash screen: the main loop's step (main.c), its passes, interrupts taken per CPU interrupt,
 * and IRP when the watchdog tripped (where the interrupted code was). */
extern volatile u32 kernel_stage, kernel_passes, irq_count[16];
extern u32 watchdog_irp;
extern int watchdog_tripped;
u32 irp_read(void);                            /* start.s: the IRP register */

/* watchdog.c: the 10 ms tick checks the audio callback and the main loop are still progressing */
extern volatile u32 watchdog_ticks;
void watchdog_start(void);
void watchdog_feed(void);                     /* the main loop is progressing */
void watchdog_feed_card(void);                /* card work is progressing: feeds, up to WATCHDOG_CARD_MS in an app call */
void watchdog_isr(void);
/* The backstop (watchdog.c): a timer the tick restarts; its event, taken as an exception whatever GIE says, is a hang */
extern volatile u32 backstop_kicks;
extern int backstop_running;
void backstop_start(void);
void backstop_stop(void);                     /* before waiting with interrupts off on purpose */

/* main.c */
void kernel_loop(void);                       /* never returns */

#endif
