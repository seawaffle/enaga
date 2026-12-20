/* Enaga: the binary interface between the firmware and an app (docs/design.md).
 *
 * The host table only grows at its end: an app built against one release runs on every later release with the
 * same ENAGA_ABI_VERSION (its runtime refuses a table shorter than its own). Any other change to the table, a
 * structure apps share or the package format raises ENAGA_ABI_VERSION (and build_app.py's ABI_VERSION), and apps
 * are built again. The Apps page offers an app by this (website/docs/developers/publishing.md). From 1.0 the
 * number doesn't change again. The boundary is plain C on purpose: apps are usually C++, but C++ ABIs are not
 * stable across compiler versions, so nothing C++ crosses it. Apps use <enaga/app.hpp> on top of this.
 *
 * An app is a flat image linked at ENAGA_APP_BASE, stored on the card as an enaga_package_header followed
 * by the payload. Enaga copies the payload to load_address, checks its CRC-32, zeroes bss_size bytes after
 * it and calls the entry with the host table. The app's runtime (runtime/runtime.cpp) sets up its heap, runs
 * its static constructors and returns the app's callback table.
 */
#ifndef ENAGA_ABI_H
#define ENAGA_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ENAGA_ABI_VERSION     1u
/* Memory, fixed for 1.x: Enaga keeps the bottom 4 MiB of DDR. The app's image starts at ENAGA_APP_BASE and
 * its heap starts directly after the image (rounded up to 4 KiB), running to the end of DDR. */
#define ENAGA_APP_BASE        0xC0400000u
#define ENAGA_APP_LIMIT       0xC8000000u   /* end of the 128 MiB DDR: image and heap end at or below this */
#define ENAGA_PACKAGE_MAGIC   0x41474E45u   /* "ENGA" little-endian */
#define ENAGA_NAME_BYTES      24u

#define ENAGA_SCREEN_W        128
#define ENAGA_SCREEN_H        128           /* canvas: row-major, one byte per pixel, grey 0 (black) to 15 */
#define ENAGA_FRAME_RATE      20u           /* draws a second, unless the app asks for more (frame_rate) */
#define ENAGA_FRAME_RATE_MAX  60u
#define ENAGA_TEXT_SCALE_MAX  8u            /* text_scaled's largest: characters 40 x 56 */
#define ENAGA_SAMPLE_RATE     48000u
#define ENAGA_BLOCK_FRAMES    64u           /* audio callback block: 1.33 ms */
#define ENAGA_USB_OUTPUTS     8u            /* stereo Outs to the computer besides Main, at high speed */

/* Keys by bit number in the panel's 48-bit switch word (docs/hardware.md "Keys"), except that the knob pushes are
 * numbered like on_encoder's knobs, A-D = 0-3 and VALUE = 4 (the switch word has B at bit 0 and A at bit 1). Bits
 * 5-7 and 10-15 have no switch. POWER is a separate input and never reaches an app. */
enum enaga_key {
    ENAGA_KEY_PUSH_A = 0, ENAGA_KEY_PUSH_B = 1, ENAGA_KEY_PUSH_C = 2, ENAGA_KEY_PUSH_D = 3,   /* knob pushes */
    ENAGA_KEY_PUSH_VALUE = 4,
    ENAGA_KEY_SELECT_LEFT = 8, ENAGA_KEY_SELECT_RIGHT = 9,      /* the selection buttons */
    ENAGA_KEY_OCTAVE_LEFT = 16, ENAGA_KEY_OCTAVE_RIGHT = 31,
    ENAGA_KEY_UP = 17, ENAGA_KEY_RIGHT = 18, ENAGA_KEY_LEFT = 24, ENAGA_KEY_DOWN = 25,
    ENAGA_KEY_OK = 23, ENAGA_KEY_CLR = 30,
    /* The 2 x 4 function block, numbered in reading order (F1-F4 upper row). Its printed labels differ between
     * SmplTrek, Lofi-12 XT and CyDrums, so Enaga numbers it (docs/hardware.md "Keys"). */
    ENAGA_KEY_F1 = 19, ENAGA_KEY_F2 = 26, ENAGA_KEY_F3 = 20, ENAGA_KEY_F4 = 27,
    ENAGA_KEY_F5 = 22, ENAGA_KEY_F6 = 29, ENAGA_KEY_F7 = 21, ENAGA_KEY_F8 = 28,
    ENAGA_KEY_STEP1 = 32,                                       /* STEP n = ENAGA_KEY_STEP1 + n - 1, n = 1..16 */
    ENAGA_KEY_COUNT = 48
};

/* Panel LEDs by logical number (docs/hardware.md "Panel MCU", which marks what is confirmed on a unit). Levels run
 * 0 (off) to ENAGA_LED_MAX; a colour an LED does not have is ignored. Every key with an LED is ENAGA_LED_KEY + its
 * enaga_key: STEP 1-16, F1-F8, CLR and OK (red and green). The
 * octave buttons have no LED. */
#define ENAGA_LED_MAX 10u
enum enaga_led {
    ENAGA_LED_PAD = 0,                      /* + pad 0-14, the id of ENAGA_EVENT_PAD: red, green, blue */
    ENAGA_LED_VOL_L = 16, ENAGA_LED_VOL_R = 17, ENAGA_LED_MIC = 18,   /* one colour: the brightest of the three */
    ENAGA_LED_VALUE = 19,                   /* the VALUE encoder: red, green, blue */
    ENAGA_LED_KEY = 64,                     /* + enaga_key */
    ENAGA_LED_COUNT = ENAGA_LED_KEY + ENAGA_KEY_COUNT
};

enum enaga_device {
    ENAGA_DEVICE_UNKNOWN = 0, ENAGA_DEVICE_SMPLTREK = 1, ENAGA_DEVICE_LOFI12XT = 2, ENAGA_DEVICE_CYDRUMS = 3,
};

/* Audio inputs, as Lofi-12 XT and CyDrums choose them: a source and a level (enaga_host_t.input). */
enum enaga_input_source {
    ENAGA_INPUT_MIC = 0,                    /* the built-in microphone, in both channels; heard only while headphones
                                             * are plugged in (silence otherwise, against feedback from the speaker) */
    ENAGA_INPUT_HIZ = 1,                    /* INPUT L as a high-impedance instrument input (guitar), both channels */
    ENAGA_INPUT_DYNAMIC_MIC = 2,            /* INPUT R through the microphone preamplifier, both channels */
    ENAGA_INPUT_LINE_STEREO = 3,            /* INPUT L and R as a stereo line input (the default) */
    ENAGA_INPUT_LINE_MONO = 4,              /* INPUT L as a mono line input, both channels */
    ENAGA_INPUT_USB = 5                     /* the computer's audio over USB (silence while it sends none); the level
                                             * is ignored. The jacks' route stays as it was */
};
enum enaga_input_level {
    ENAGA_INPUT_LOW = 0,                    /* Hi-Z and dynamic mic: no front-end gain; line: the -20 dB PAD */
    ENAGA_INPUT_NORMAL = 1,                 /* Hi-Z: +10 dB stage; dynamic mic: preamplifier on; line: no PAD */
    ENAGA_INPUT_HIGH = 2                    /* Hi-Z: +10 dB stage and +10 dB in the codec; dynamic mic: preamplifier
                                             * and +21 dB in the codec; line: as NORMAL. The built-in mic has one level */
};

enum enaga_event_type {
    ENAGA_EVENT_KEY = 1,                    /* id: key bit; value: 1 down, 0 up */
    ENAGA_EVENT_ENCODER = 2,                /* id: 0-3 = A-D, 4 = VALUE; value: signed detents */
    ENAGA_EVENT_PAD = 3,                    /* id: pad 0-14; value: 14-bit pressure reading, every reading (raw) */
    /* Pads as notes, before the raw reading that caused them. The PADS setting sets the threshold: a press at
     * 1,600 / 1,000 / 600 (LOW / MEDIUM / HIGH), a release below 3/4 of that. */
    ENAGA_EVENT_PAD_PRESS = 4,              /* id: pad 0-14; value: velocity 1-127, from the readings over the threshold */
    ENAGA_EVENT_PAD_RELEASE = 5,            /* id: pad 0-14 */
    ENAGA_EVENT_CARD = 6,                   /* value: 1 a card was inserted and mounted, 0 the card was removed,
                                             * or a negative enaga_file_error when an inserted card cannot be used */
    /* Pad pressure, while a pad is held: once it is pressed 200 more than it settled at (about 150 ms after the
     * press), the mean of its last 9 readings on a cube curve from the threshold to 3,300, sent when it moves by
     * more than 1. Only between that pad's press and release. */
    ENAGA_EVENT_PAD_PRESSURE = 7,           /* id: pad 0-14; value: 0-127 */
    /* One complete MIDI message other than SysEx (those go to enaga_app_t.midi_sysex): channel messages, system
     * common and real-time. Running status is expanded; a note on with velocity 0 arrives as a note off (0x8n,
     * velocity 0); active sensing is handled by Enaga (not delivered; when it stops, every channel gets All Notes
     * Off, CC 123). Delivered whether or not the Enaga menu is open. */
    ENAGA_EVENT_MIDI = 8,                   /* id: enaga_midi_port it came from; value: status | data1 << 8 |
                                             * data2 << 16 (unused data bytes 0) */
    ENAGA_EVENT_TRANSPORT = 9               /* id: enaga_transport; value: the clock position, in ticks */
};

/* The tempo clock (clock_* in enaga_host_t): ticks of ENAGA_CLOCK_PPQN to the quarter note. Its source is the user's
 * CLOCK SRC setting. */
#define ENAGA_CLOCK_PPQN 96u
enum enaga_clock_source {
    ENAGA_CLOCK_INTERNAL = 0,               /* the app drives it (clock_control) */
    ENAGA_CLOCK_MIDI = 1,                   /* MIDI clock and transport at MIDI IN */
    ENAGA_CLOCK_SYNC = 2                    /* pulses at SYNC IN, 2 to the quarter note */
};
enum enaga_clock_command {                  /* clock_control; with an outside source they return -1 */
    ENAGA_CLOCK_START = 1,                  /* from tick 0 */
    ENAGA_CLOCK_STOP = 2,
    ENAGA_CLOCK_CONTINUE = 3,               /* from where it stopped (or was located) */
    ENAGA_CLOCK_LOCATE = 4,                 /* value: the position in ticks */
    ENAGA_CLOCK_TEMPO = 5                   /* value: BPM x 100, 2000-30000 */
};
enum enaga_transport {                      /* ENAGA_EVENT_TRANSPORT's id */
    ENAGA_TRANSPORT_START = 1,
    ENAGA_TRANSPORT_STOP = 2,
    ENAGA_TRANSPORT_CONTINUE = 3,
    ENAGA_TRANSPORT_LOCATE = 4
};
typedef struct enaga_clock_state {
    uint32_t running;                       /* 1 while the clock runs */
    uint32_t source;                        /* enaga_clock_source */
    float tempo;                            /* BPM: the app's (INTERNAL) or the outside clock's, measured */
    uint32_t position;                      /* whole ticks */
    float fraction;                         /* and the part of the next, 0-1 */
} enaga_clock_state_t;
typedef struct enaga_clock_tick {
    uint32_t tick;                          /* the tick's number (position) */
    uint32_t frame;                         /* the frame of the audio block it falls on, 0 - block_frames-1 */
} enaga_clock_tick_t;

/* MIDI ports, as bits: a message's source (ENAGA_EVENT_MIDI's id), and where midi_send sends. */
enum enaga_midi_port {
    ENAGA_MIDI_DIN = 1,                     /* the MIDI IN / OUT jacks */
    ENAGA_MIDI_USB = 2                      /* USB MIDI, while a computer has the unit configured */
};
/* midi_sysex flags */
enum enaga_sysex_flags {
    ENAGA_SYSEX_START = 1,                  /* this chunk begins with F0 */
    ENAGA_SYSEX_END = 2,                    /* the message ends with this chunk */
    ENAGA_SYSEX_CUT = 4                     /* with END: it ended without F7 (another status byte arrived) */
};

typedef struct enaga_event {
    uint16_t type;
    uint16_t id;
    int32_t value;
    uint32_t ms;                            /* when it happened (pads, DIN MIDI) or was read */
} enaga_event_t;

/* On the card: this header, then load_size payload bytes, then the icon when flags has ENAGA_PACKAGE_ICON.
 * 64 bytes, little-endian. The icon is ENAGA_ICON_SIZE x ENAGA_ICON_SIZE greys (0-15), row by row, two pixels a
 * byte with the left one in the high nibble; the Enaga menu shows it beside the app's name (a generic icon when
 * there is none). tools/build_app.py makes it from icon.txt in the app's folder. */
#define ENAGA_PACKAGE_ICON    1u            /* flags: the icon follows the payload */
#define ENAGA_ICON_SIZE       16
#define ENAGA_ICON_BYTES      (ENAGA_ICON_SIZE * ENAGA_ICON_SIZE / 2)

typedef struct enaga_package_header {
    uint32_t magic;                         /* ENAGA_PACKAGE_MAGIC */
    uint32_t header_size;                   /* sizeof(enaga_package_header_t); the payload starts here */
    uint32_t abi_version;                   /* ENAGA_ABI_VERSION the app was built against */
    uint32_t load_address;                  /* ENAGA_APP_BASE */
    uint32_t load_size;                     /* payload bytes */
    uint32_t bss_size;                      /* bytes zeroed directly after the payload */
    uint32_t entry_offset;                  /* enaga_entry_t, from load_address */
    uint32_t crc32;                         /* IEEE CRC-32 of the payload */
    uint32_t app_version;                   /* the app's own version, shown by Enaga */
    uint32_t flags;                         /* ENAGA_PACKAGE_ICON or 0 */
    char name[ENAGA_NAME_BYTES];            /* NUL-padded display name */
} enaga_package_header_t;

/* Files (docs/design.md "Files"). Paths are absolute card paths in UTF-8 ("/SAMPLES/Kick 01.wav"); names
 * compare without regard to case. An app reads anywhere and writes only in its own folder,
 * /ENAGA/DATA/<package name>/, and the shared /SAMPLES/ and /RECORD/ (folders are created as needed).
 * Every file call is for the main context: from audio() it returns ENAGA_FILE_WRONG_CONTEXT. New file errors stay
 * above -64: -64 to -127 are the SDK libraries' own (enaga::wav::not_wav...), in the same results. */
enum enaga_file_error {
    ENAGA_FILE_OK = 0,
    ENAGA_FILE_NO_CARD = -1,                /* no card, or it was removed (handles opened before are dead) */
    ENAGA_FILE_NOT_FOUND = -2,
    ENAGA_FILE_EXISTS = -3,
    ENAGA_FILE_FULL = -4,                   /* the card is full: a write stored fewer bytes */
    ENAGA_FILE_DENIED = -5,                 /* a write outside the app's areas, or a read-only file */
    ENAGA_FILE_TOO_MANY = -6,               /* ENAGA_FILES_OPEN files already open, or the request queue is full */
    ENAGA_FILE_CARD_ERROR = -7,             /* the card or its file system failed */
    ENAGA_FILE_CANCELLED = -8,              /* the handle was closed before the request ran */
    ENAGA_FILE_BAD_PATH = -9,               /* not absolute, ".." or "." in it, an empty part, too long */
    ENAGA_FILE_BAD_HANDLE = -10,
    ENAGA_FILE_TOO_BIG = -11,               /* the file is larger than the buffer given */
    ENAGA_FILE_BUSY = -12,                  /* open elsewhere for writing, or the handle has requests pending */
    ENAGA_FILE_WRONG_CONTEXT = -13
};
#define ENAGA_FILES_OPEN      16u           /* open files per app */
#define ENAGA_FILE_PATH_MAX   255u          /* bytes, without the terminating NUL */
enum enaga_file_mode {
    ENAGA_FILE_READ = 1,
    ENAGA_FILE_WRITE = 2                    /* created, or emptied if it exists */
};
#define ENAGA_FILE_FOLDER     1u            /* enaga_file_info flags */
typedef struct enaga_file_info {
    char name[256];                         /* UTF-8, no folder part */
    uint32_t size;                          /* bytes (files of 4 GiB or more read as 0xFFFFFFFF) */
    uint32_t flags;                         /* ENAGA_FILE_FOLDER */
} enaga_file_info_t;
/* Completion of an asynchronous request, in the main context: result is the byte count (reads, writes,
 * loads), the number of entries (lists) or a negative enaga_file_error. Requests run in the order made. */
typedef void (*enaga_file_done_t)(void *user, int32_t result);
typedef void (*enaga_file_entry_t)(void *user, const enaga_file_info_t *entry);

/* Streams: a file played into the audio context, or recorded from it, through a ring buffer the app gives
 * (docs/design.md "Streaming"). Enaga keeps a playback ring topped up, and a recording ring drained to the card,
 * in the main loop, before the file request queue. In audio() the app reads or writes the ring, which never
 * waits: a playback ring that runs dry gives what it has, a recording ring that is full takes what fits, and
 * either counts an underrun. Open, create, status and close are for the main context; read and write for any,
 * one context per stream. */
#define ENAGA_STREAMS         16u           /* open streams per app, besides ENAGA_FILES_OPEN files */
#define ENAGA_STREAM_RING_MIN 4096u         /* ring sizes: a power of two, at least this */
enum enaga_stream_state {
    ENAGA_STREAM_FILLING = 0,               /* playback: the ring has not yet been full */
    ENAGA_STREAM_RUNNING = 1,               /* playback: it has (or holds the rest of the file); recording: always */
    ENAGA_STREAM_ENDED = 2                  /* playback: the whole file has been read out */
};                                          /* or a negative enaga_file_error: the card went, failed or is full */
typedef struct enaga_stream_status {
    int32_t state;                          /* enaga_stream_state or a negative enaga_file_error */
    uint32_t position;                      /* bytes the app has read or written so far */
    uint32_t buffered;                      /* bytes in the ring: ready to play, or not yet on the card */
    uint32_t underruns;                     /* reads or writes that moved fewer bytes than asked (not a playback's end) */
} enaga_stream_status_t;

/* Services Enaga gives the app. Pointers stay valid until the app is unloaded. */
typedef struct enaga_host {
    uint32_t abi_version;                   /* ENAGA_ABI_VERSION of the running firmware */
    uint32_t size;                          /* sizeof(enaga_host_t) of the running firmware */
    void *heap;                             /* from the end of the app image to ENAGA_APP_LIMIT, 4 KiB aligned */
    uint32_t heap_size;
    void (*log)(const char *text);          /* one line on Enaga's log */
    uint32_t (*ms)(void);                   /* milliseconds since boot */
    void (*fatal)(const char *reason);      /* does not return: Enaga shows the reason and unloads the app */
    uint32_t sample_rate;                   /* ENAGA_SAMPLE_RATE */
    uint32_t block_frames;                  /* frames per audio callback */
    void (*text)(uint8_t *canvas, int x, int y, const char *text, uint8_t grey);   /* 5 x 7 font, 6 px advance */
    uint32_t (*audio_load)(void);           /* last audio block's cost, per mille of its real-time budget */
    uint32_t (*audio_load_peak)(void);      /* highest since the app started */
    void (*led)(uint32_t led, uint32_t red, uint32_t green, uint32_t blue);   /* enaga_led; main context only */

    /* Files. Each returns ENAGA_FILE_OK, a count, a handle (0 or more) or a negative enaga_file_error.
     * Immediate: they finish before returning, stalling the main loop (never audio) meanwhile. */
    int32_t (*file_open)(const char *path, uint32_t mode);       /* a handle; ENAGA_FILES_OPEN at most */
    int32_t (*file_close)(int32_t file);                         /* pending requests end ENAGA_FILE_CANCELLED */
    int32_t (*file_size)(int32_t file);
    int32_t (*file_seek)(int32_t file, uint32_t position);       /* ENAGA_FILE_BUSY while requests are pending */
    int32_t (*file_info)(const char *path, enaga_file_info_t *info);
    int32_t (*file_remove)(const char *path);                    /* a file, or an empty folder */
    int32_t (*file_make_folder)(const char *path);               /* parents too; ENAGA_FILE_OK if it exists */
    /* Whole small files (settings, patches). file_save writes NAME.TMP, then replaces NAME with it, so a card
     * pulled or power lost mid-save leaves the old file or the new one; file_read_all falls back to NAME.TMP
     * when NAME is missing. */
    int32_t (*file_read_all)(const char *path, void *buffer, uint32_t max);   /* bytes */
    int32_t (*file_save)(const char *path, const void *data, uint32_t bytes);
    /* Asynchronous: ENAGA_FILE_OK once queued, then `done` with the result. The buffer belongs to Enaga until
     * then. Worked on in the main loop between the app's callbacks, a slice per pass. */
    int32_t (*file_read)(int32_t file, void *buffer, uint32_t bytes, enaga_file_done_t done, void *user);
    int32_t (*file_write)(int32_t file, const void *data, uint32_t bytes, enaga_file_done_t done, void *user);
    int32_t (*file_load)(const char *path, void *buffer, uint32_t max, enaga_file_done_t done, void *user);
    int32_t (*file_list)(const char *path, enaga_file_entry_t entry, enaga_file_done_t done, void *user);
    const char *(*file_data_folder)(void);  /* the app's own folder, "/ENAGA/DATA/<package name>"; run from memory
                                               (sent over USB), "/ENAGA/DATA/TRY/<its name>" */
    /* Streams (above). Open, create and close return a stream (0 or more), ENAGA_FILE_OK or an error; the ring
     * belongs to Enaga until close. */
    int32_t (*stream_open)(const char *path, uint32_t offset, void *ring, uint32_t ring_bytes);   /* playback from offset */
    int32_t (*stream_create)(const char *path, uint32_t reserve, void *ring, uint32_t ring_bytes);
                                            /* recording: a new file starting with `reserve` zero bytes (a header) */
    uint32_t (*stream_read)(int32_t stream, void *out, uint32_t bytes);           /* bytes read; never waits */
    uint32_t (*stream_write)(int32_t stream, const void *data, uint32_t bytes);   /* bytes taken; never waits */
    int32_t (*stream_status)(int32_t stream, enaga_stream_status_t *status);
    /* A recording is written out to the end first, then `header` (if any) over the file's first bytes, so a
     * WAV header with the final size can go in the reserved space; this waits for the card. On a card that
     * filled, the header is still written (ENAGA_FILE_FULL): the file holds status's position less buffered. */
    int32_t (*stream_close)(int32_t stream, const void *header, uint32_t header_bytes);

    /* System. Main context. */
    void (*open_menu)(void);                /* opens the Enaga menu once the current callback returns, as F1 + POWER */
    void (*set_busy)(uint32_t busy);        /* non-zero: do not switch off for being idle (AUTO OFF), e.g. while
                                             * playing or recording unattended; cleared when the app stops */
    /* The built-in speaker plays when the user's SPEAKER setting is ON and the app has not muted it; plugging in
     * headphones cuts it in hardware. Muting is for e.g. monitoring the built-in microphone (feedback), as the
     * original firmware does. Reset to unmuted when the app stops. */
    void (*speaker)(uint32_t on);
    /* 1 while headphones are plugged in, else 0 (GP3[8], high with a plug in PHONES; the other jacks do not
     * change it). The speaker is cut in hardware meanwhile. */
    int32_t (*headphones)(void);
    /* Which device of the family this is (enaga_device), from its bootloader: ENAGA_DEVICE_UNKNOWN when none of
     * the known ones was recognised. The board and its use are the same; the printed labels differ. */
    uint32_t (*device)(void);
    /* Chooses the audio input (enaga_input_source, enaga_input_level): 0, or -1 for an unknown source or level,
     * -2 if the codec did not answer. The input is silent for about 10 ms around the change. Main context; it
     * takes a few milliseconds (codec writes). Reset to LINE_STEREO, NORMAL when the app stops. */
    int32_t (*input)(uint32_t source, uint32_t level);
    /* MIDI. midi_send queues complete messages (one or several, SysEx included, each starting with its status
     * byte; no running status) for `ports` (enaga_midi_port bits; 0 = where the user's MIDI OUT setting sends):
     * 0 when queued whole, -1 when a queue lacks room (nothing is queued, so a message is never cut) or the data
     * does not start with a status byte. A single real-time byte (F8-FF) goes ahead of anything queued. Main or
     * audio context. midi_channel: the user's MIDI CH setting, 0-15, for an app to listen and send on. */
    int32_t (*midi_send)(uint32_t ports, const uint8_t *data, uint32_t bytes);
    uint32_t (*midi_channel)(void);
    /* The clock. clock_control (enaga_clock_command): 0, or -1 when the source is not INTERNAL or the value is out
     * of range; main context. clock_state: main or audio context (in audio, as of the current block's start).
     * clock_ticks: audio context only, the ticks that fall in the block being computed, with their frames;
     * returns how many (at most `max`). */
    int32_t (*clock_control)(uint32_t command, int32_t value);
    void (*clock_state)(enaga_clock_state_t *state);
    uint32_t (*clock_ticks)(enaga_clock_tick_t *ticks, uint32_t max);
    /* The battery: 0-4 (4 full) while the unit runs on batteries, -1 on USB or adapter power. It follows the
     * voltage over several seconds, with the user's BATTERY setting for the thresholds. At 0 Enaga warns, then
     * switches the unit off (stopping the app as POWER does) if it stays there. Main context. */
    int32_t (*battery)(void);
    /* USB outputs: at high speed the computer records 9 stereo pairs from the unit, Main (the app's `out`, before
     * VOLUME) and Out 1-8. usb_send: audio context only; adds `frames` frames of interleaved stereo float (as `out`)
     * to Out `out` (1-8) for this block; calls for the same Out add up, an Out with none is silent, clipped at
     * +-1.0. Ignored when nothing takes it. usb_outputs: any context; ENAGA_USB_OUTPUTS (8) while a computer
     * records from the unit at high speed, else 0 (at full speed it records Main alone). */
    void (*usb_send)(uint32_t out, const float *stereo, uint32_t frames);
    int32_t (*usb_outputs)(void);
    /* The background worker: one job at a time, on its own stack, for work too long for one update() (a project
     * load, a bounce). worker_start (main context, not from the job): runs job(user) from the next pass; 0, or -1
     * while a job is running. The job runs where the main loop would sleep and must call worker_yield in its
     * loops, at least every few milliseconds: it returns at once within the job's slice (1 ms) and otherwise lets
     * Enaga's main loop (input, update, draw, the card) run first. worker_yield returns 1, or 0 once the app is
     * stopping: the job then has 0.5 s to return before stop() runs. Outside the job it returns 1 at once. Never
     * during update, draw or an event, so no locks are needed against them; audio interrupts it as usual. Paused
     * while the Enaga menu is open. A job that doesn't yield for 1 s stops the app (APP NOT RESPONDING).
     * worker_running: 1 from worker_start until the job returns. */
    int32_t (*worker_start)(void (*job)(void *user), void *user);
    int32_t (*worker_yield)(void);
    int32_t (*worker_running)(void);
    /* The audio load, beyond the last block's (audio_load): audio_load_average, smoothed over about 0.34 s (256
     * blocks; a block's cost counts at most 4000); audio_load_max, the highest since the app started or last
     * passed reset != 0, which then starts a new window; audio_overruns, blocks since the app started that ran
     * past their budget or weren't refilled in time (each one a click). Per mille of the block's budget, as
     * audio_load. Any context; reset from one context only. */
    uint32_t (*audio_load_average)(void);
    uint32_t (*audio_load_max)(int32_t reset);
    uint32_t (*audio_overruns)(void);
    /* Extra gain on the input, in half decibels (0-119), in the codec's amplifiers ahead of its converters, on both
     * channels: added to what `input`'s source and level set, the sum held at 59.5 dB. 0, -1 out of range, -2 if the
     * codec did not answer. The sound is not interrupted: the codec moves half a decibel at a time. Kept when `input`
     * changes, without effect on ENAGA_INPUT_USB, and back to 0 when the app stops. Main context; under 1 ms. */
    int32_t (*input_gain)(uint32_t half_db);
    /* Renames or moves a file or folder, making the folders above `to`. Both paths where the app may write. Nothing is
     * replaced: ENAGA_FILE_EXISTS when `to` is there already (but the case of a name can change). ENAGA_FILE_BUSY while
     * it is open, ENAGA_FILE_BAD_PATH for a folder into itself. Immediate, like file_remove. */
    int32_t (*file_rename)(const char *from, const char *to);
    /* As text, each of the font's pixels a block of scale x scale (1 to ENAGA_TEXT_SCALE_MAX; others draw nothing):
     * characters 5 x 7 times the scale, 6 x scale apart. */
    void (*text_scaled)(uint8_t *canvas, int x, int y, const char *text, uint8_t grey, uint32_t scale);
    /* How often draw is called, at most: ENAGA_FRAME_RATE (20, as an app starts) to ENAGA_FRAME_RATE_MAX (60) times a
     * second. 0, or -1 out of range. Frames beyond 20 a second are left out while a stream runs low. Main context. */
    int32_t (*frame_rate)(uint32_t fps);
    /* Background copies: `bytes` from src to dst by the EDMA's second transfer controller, which nothing else uses, so
     * update(), the worker and the audio carry on meanwhile. Both ranges in the app's own memory (its image and heap),
     * not overlapping. copy_start (main context, the worker's job included): a copy number (0 or more), -1 for a range
     * outside the app's memory, overlapping ranges or a call from audio(), -2 while ENAGA_COPIES copies wait. Copies
     * run one after another in the order started. The app must not write src, nor read or write dst, until copy_done
     * says the copy is done. copy_done (any context): 1 once the copy has finished, else 0. */
    int32_t (*copy_start)(void *dst, const void *src, uint32_t bytes);
    int32_t (*copy_done)(int32_t copy);
    /* Enaga 1.1. A playback stream plays on from byte `offset` of its file (past the end: at the end). What its ring
     * held is dropped: read gives nothing (and counts no underrun), and status says ENAGA_STREAM_FILLING, until the ring
     * has filled from there; position counts on. Returns at once, the move done on the card's own context; the stream's
     * file has its clusters mapped once opened, so moving in it reads nothing of the file system. ENAGA_FILE_OK,
     * ENAGA_FILE_BAD_HANDLE (not open, or a recording), or the stream's error. The main context, or the audio
     * context (as read: one context per stream), so a player can move at once where audio finds it should. */
    int32_t (*stream_seek)(int32_t stream, uint32_t offset);
    /* Enaga 1.1. The card's free space and its size, in KiB (to 4 TiB), either pointer may be 0. Free space is FatFs's
     * count of free clusters, kept up to date as files grow and go, so asking costs nothing and is current to the
     * last cluster a stream took. ENAGA_FILE_OK; ENAGA_FILE_BUSY while Enaga is still counting (after the card is
     * mounted, on exFAT or a FAT32 card without a trusted count: done once no stream is open, so an app asking with a
     * stream open may wait until it closes); ENAGA_FILE_NO_CARD; ENAGA_FILE_WRONG_CONTEXT. Main context. */
    int32_t (*card_space)(uint32_t *free_kib, uint32_t *total_kib);
} enaga_host_t;

/* What the app gives Enaga. Every callback receives `context`; any callback may be 0. */
typedef struct enaga_app {
    uint32_t abi_version;                   /* ENAGA_ABI_VERSION the app was built against */
    uint32_t size;                          /* sizeof(enaga_app_t) when the app was built */
    const char *name;
    void *context;
    int (*init)(void *context);             /* 0 on success */
    void (*update)(void *context, uint32_t ms);
    void (*draw)(void *context, uint8_t *canvas);   /* 20 times a second (frame_rate); ENAGA_SCREEN_W x _H bytes */
    void (*stop)(void *context);            /* before unloading; save state here */
    void (*event)(void *context, const enaga_event_t *event);   /* main context */
    /* Audio context (EDMA interrupt): `frames` interleaved stereo frames, L R L R, full scale +-1.0. `in` is
     * the codec input, `out` is written completely. No file access, drawing, allocation or blocking. */
    void (*audio)(void *context, const float *in, float *out, uint32_t frames);
    /* MIDI System Exclusive, in chunks of up to ENAGA_SYSEX_CHUNK bytes as they arrive (enaga_sysex_flags): the
     * first starts with F0, the last ends with F7 unless CUT. Real-time messages inside one arrive as events
     * meanwhile. Main context. Enaga calls it only if `size` covers it. */
    void (*midi_sysex)(void *context, uint32_t port, const uint8_t *data, uint32_t bytes, uint32_t flags);
} enaga_app_t;

#define ENAGA_SYSEX_CHUNK 256u
#define ENAGA_COPIES      8u                /* background copies started and not yet done, per app */

typedef const enaga_app_t *(*enaga_entry_t)(const enaga_host_t *host);

#ifdef __cplusplus
}
#endif

#endif
