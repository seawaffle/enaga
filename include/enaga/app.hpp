// Enaga: the C++ app interface over <enaga/abi.h>. Provisional until 1.0.
//
//     #include <enaga/app.hpp>
//     class Synth : public enaga::App {
//         bool init() override { enaga::log("hello"); return true; }
//     };
//     ENAGA_APP(Synth)
//
// The app object is constructed after the app's static constructors have run and destroyed never: Enaga
// discards an app's memory when unloading it, after calling stop(). Compiled -fno-exceptions -fno-rtti.
#pragma once

#include <enaga/abi.h>
#include <stddef.h>

namespace enaga {

const enaga_host_t &host();                 // defined by the app runtime

inline void log(const char *text) { host().log(text); }
inline uint32_t ms() { return host().ms(); }
namespace detail { inline uint32_t event_ms = 0; }
// In an event callback (on_key, on_pad_press, on_midi...): when the event happened, in ms(). Pads and DIN MIDI are
// stamped as they arrive, within 1.33 ms, so an event can be older than ms() when the main loop was busy; keys,
// knobs and USB MIDI when Enaga read them.
inline uint32_t event_ms() { return detail::event_ms; }
inline uint32_t audio_load() { return host().audio_load(); }          // per mille of the block budget
inline uint32_t audio_load_peak() { return host().audio_load_peak(); }
inline uint32_t audio_load_average() { return host().audio_load_average(); }   // smoothed over about 0.34 s
inline uint32_t audio_load_max(bool reset = false) { return host().audio_load_max(reset ? 1 : 0); }
inline uint32_t audio_overruns() { return host().audio_overruns(); }          // since the app started

// Panel LEDs, levels 0 (off) to ENAGA_LED_MAX (enaga_led in abi.h). Main context only: ignored from audio().
inline void pad_led(int pad, unsigned red, unsigned green, unsigned blue) {
    host().led(ENAGA_LED_PAD + pad, red, green, blue);       // pad 0-14, as in on_pad
}
inline void step_led(int step, unsigned red, unsigned green) {   // STEP 1-16
    host().led(int(ENAGA_LED_KEY) + ENAGA_KEY_STEP1 + step - 1, red, green, 0);
}
inline void button_led(int key, unsigned red, unsigned green) {  // enaga_key of a button with an LED
    host().led(int(ENAGA_LED_KEY) + key, red, green, 0);
}
inline void vol_led(int channel, unsigned level) {               // 0 = VOL L, 1 = VOL R
    host().led(ENAGA_LED_VOL_L + channel, level, level, level);
}
inline void mic_led(unsigned level) { host().led(ENAGA_LED_MIC, level, level, level); }
inline void value_led(unsigned red, unsigned green, unsigned blue) { host().led(ENAGA_LED_VALUE, red, green, blue); }

namespace system {
// Opens the Enaga menu once the current callback returns, as F1 + POWER does; the app is paused meanwhile.
inline void open_menu() { host().open_menu(); }
// While busy, Enaga does not switch the unit off for being idle (the AUTO OFF setting). Cleared when the app stops.
inline void set_busy(bool busy) { host().set_busy(busy ? 1u : 0u); }
// Mutes (false) or releases (true) the built-in speaker, e.g. while monitoring the built-in microphone. The user's
// SPEAKER setting still wins, and headphones cut the speaker anyway. Released again when the app stops.
inline void speaker(bool on) { host().speaker(on ? 1u : 0u); }
// True while headphones are plugged in (the speaker is then cut in hardware). Poll it, e.g. in update().
inline bool headphones() { return host().headphones() != 0; }
// Chooses the audio input: a source (ENAGA_INPUT_MIC, _HIZ, _DYNAMIC_MIC, _LINE_STEREO, _LINE_MONO, _USB: the
// computer's audio over USB) and a level
// (ENAGA_INPUT_LOW, _NORMAL, _HIGH), enaga_input_source / enaga_input_level in abi.h. 0 on success, -1 for an unknown
// source or level, -2 if the codec did not answer. One-input sources arrive in both channels; the built-in mic is
// silent unless headphones are in. The input is quiet for about 10 ms around the change. Back to LINE_STEREO, NORMAL
// when the app stops.
inline int input(int source, int level = ENAGA_INPUT_NORMAL) { return host().input(uint32_t(source), uint32_t(level)); }
// Extra gain on the input in dB, 0 to 59.5 in steps of 0.5, added to what the source and level set (59.5 in all at
// most). Moves without a break in the sound, so a knob can drive it. 0 on success, -1 out of range, -2 if the codec did
// not answer. Kept when input() changes, so set it again for a source that wants another; no effect on
// ENAGA_INPUT_USB; back to 0 when the app stops.
inline int input_gain(float db) {
    return db >= 0.0f && db <= 59.5f ? int(host().input_gain(uint32_t(db * 2.0f + 0.5f))) : -1;   // NaN: -1
}
// Which device Enaga runs on: ENAGA_DEVICE_SMPLTREK, _LOFI12XT, _CYDRUMS or _UNKNOWN (enaga_device in abi.h).
// Same board and controls in the same places; use it for what differs, such as the labels printed on the panel.
inline int device() { return int(host().device()); }
// The battery: 0-4 (4 full) on batteries, -1 on USB or adapter power. Changes slowly (several seconds); poll it.
// At 0 Enaga warns and then switches the unit off, stopping the app as POWER does: save what matters in stop().
inline int battery() { return int(host().battery()); }
// How often draw() is called, at most: 20 times a second unless the app asks for more, up to 60. 0, or -1 out of
// range. Each draw() takes time from update(), the worker and the card, so ask where it shows (a scope, meters) and go
// back to 20 after. Frames beyond 20 a second are left out while a stream runs low. Back to 20 when the app stops.
inline int frame_rate(int fps) { return host().frame_rate(uint32_t(fps)); }
}  // namespace system

// USB outputs. At high speed a computer records 9 stereo pairs from the unit: Main (the app's `out`, as always) and
// Out 1-8, which the app fills from audio(). Older firmware has none: send does nothing and outputs() is 0.
namespace usb {
// Audio context only. Adds `frames` frames of interleaved stereo (L R L R, like `out`) to Out `out` (1-8) for this
// block. Calls for the same Out add up; an Out nobody adds to is silent. Before VOLUME, clipped at +-1.0 like out.
inline void send(int out, const float *stereo, uint32_t frames) {
    if (host().size > offsetof(enaga_host_t, usb_send)) host().usb_send(uint32_t(out), stereo, frames);
}
// ENAGA_USB_OUTPUTS (8) while a computer records all 18 channels from the unit (its Multitrack device), else 0 (at
// full speed, or only the stereo Main device recorded, as Windows' shared mode does). For skipping work nobody hears; send() is harmless either way. Any context.
inline int outputs() {
    return host().size > offsetof(enaga_host_t, usb_outputs) ? int(host().usb_outputs()) : 0;
}
}  // namespace usb

// The background worker: one job at a time on its own stack, for work too long for one update() (loading a
// project, a bounce, analysis), so init() can start it and return at once. The job runs in the main context where
// Enaga would otherwise sleep, never during update(), draw() or an event, so no locks are needed against them. It
// must call yield() in its loops, at least every few milliseconds; a job that doesn't for 1 s stops the app. Paused
// while the Enaga menu is open. On a PC (tools/host_test.py) start() runs the job to its end before returning.
//
//     bool init() override { enaga::worker::start(this, [](void *app) { static_cast<MyApp *>(app)->load(); }); return true; }
//     void load() { for (int i = 0; i < kParts; i++) { load_part(i); if (!enaga::worker::yield()) return; } }
//     void draw(uint8_t *canvas) override { if (enaga::worker::running()) draw_loading(canvas); else ... }
namespace worker {
// Main context, not from the job itself. Starts job(user) from the next pass; false while a job is still running.
inline bool start(void *user, void (*job)(void *user)) { return host().worker_start(job, user) == 0; }
// From the job: returns at once within its 1 ms slice, else lets Enaga's main loop (input, update, draw, the card)
// run first. true to carry on; false once the app is stopping: return within 0.5 s, after closing what must be
// closed, and stop() runs next. Elsewhere it returns true at once.
inline bool yield() { return host().worker_yield() != 0; }
// From start() until the job returns. Any context.
inline bool running() { return host().worker_running() != 0; }
}  // namespace worker

// Background copies: large moves of memory (a sample into place, a bank of patterns, a buffer for a bounce) by the
// EDMA's second transfer controller, so update(), the worker and the audio carry on while it copies. Worth it from
// about 16 KiB; below that memcpy is as quick. While a copy runs, the CPU's own reads and writes of memory that isn't
// in its cache are slower (docs/api.md, "Background copies"). On a PC (tools/host_test.py) start() copies at once.
//
//     int copy = enaga::copy::start(sample_, loaded_, bytes);   // -1: refused; -2: ENAGA_COPIES waiting already
//     ...
//     if (copy >= 0 && enaga::copy::done(copy)) use(sample_);
namespace copy {
// Main context (the worker's job included). Both ranges in the app's own memory, not overlapping. Until done(), don't
// write src, and don't read or write dst. A copy number (0 or more), or -1 or -2 as above. Copies run in order.
inline int start(void *dst, const void *src, uint32_t bytes) { return int(host().copy_start(dst, src, bytes)); }
// Any context: true once the copy has finished.
inline bool done(int copy) { return host().copy_done(copy) != 0; }
}  // namespace copy

namespace detail {
template <class Plot> void arc(int r, Plot plot) {             // an eighth of a circle: (a, b), a >= b, from (r, 0)
    int a = r, b = 0, error = 1 - r;
    while (a >= b) {
        plot(a, b);
        b++;
        if (error < 0) error += 2 * b + 1;
        else { a--; error += 2 * (b - a) + 1; }
    }
}
}  // namespace detail

// The draw target: ENAGA_SCREEN_W x ENAGA_SCREEN_H bytes, row-major, grey 0-15.
class Canvas {
public:
    explicit Canvas(uint8_t *pixels) : pixels_(pixels) {}
    static constexpr int width = ENAGA_SCREEN_W, height = ENAGA_SCREEN_H;
    // clear and rect fill whole rows with memset (doublewords), not a byte and a pointer reload a pixel.
    void clear(uint8_t grey = 0) { __builtin_memset(pixels_, grey, width * height); }
    void pixel(int x, int y, uint8_t grey) {
        if (unsigned(x) < unsigned(width) && unsigned(y) < unsigned(height)) pixels_[y * width + x] = grey;
    }
    void rect(int x, int y, int w, int h, uint8_t grey) {     // clipped to the screen
        int x_end = x + w > width ? width : x + w, y_end = y + h > height ? height : y + h;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x >= x_end) return;
        for (uint8_t *row = pixels_ + y * width + x; y < y_end; y++, row += width)
            __builtin_memset(row, grey, size_t(x_end - x));
    }
    // size 2-8: larger, each of the font's pixels a block that size (characters 6 x size apart, 7 x size high).
    void text(int x, int y, const char *s, uint8_t grey = 15, int size = 1) {
        if (size == 1) host().text(pixels_, x, y, s, grey);
        else host().text_scaled(pixels_, x, y, s, grey, uint32_t(size));
    }
    void frame(int x, int y, int w, int h, uint8_t grey) {     // a rectangle's outline, 1 pixel wide
        if (w <= 0 || h <= 0) return;
        rect(x, y, w, 1, grey);
        rect(x, y + h - 1, w, 1, grey);
        rect(x, y, 1, h, grey);
        rect(x + w - 1, y, 1, h, grey);
    }
    void line(int x0, int y0, int x1, int y1, uint8_t grey) {  // both ends drawn
        const int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
        const int step_x = x1 > x0 ? 1 : -1, step_y = y1 > y0 ? 1 : -1;
        for (int error = dx - dy;;) {
            pixel(x0, y0, grey);
            if (x0 == x1 && y0 == y1) return;
            const int twice = 2 * error;
            if (twice > -dy) { error -= dy; x0 += step_x; }
            if (twice < dx) { error += dx; y0 += step_y; }
        }
    }
    void circle(int x, int y, int r, uint8_t grey) {           // the outline, 2 r + 1 across, centred on (x, y)
        const auto plot = [&](int a, int b) {
            for (int sx = -1; sx <= 1; sx += 2)
                for (int sy = -1; sy <= 1; sy += 2) {
                    pixel(x + sx * a, y + sy * b, grey);
                    pixel(x + sx * b, y + sy * a, grey);
                }
        };
        detail::arc(r, plot);
    }
    void disc(int x, int y, int r, uint8_t grey) {             // the same, filled
        const auto plot = [&](int a, int b) {
            rect(x - a, y - b, 2 * a + 1, 1, grey);
            rect(x - a, y + b, 2 * a + 1, 1, grey);
            rect(x - b, y - a, 2 * b + 1, 1, grey);
            rect(x - b, y + a, 2 * b + 1, 1, grey);
        };
        detail::arc(r, plot);
    }
    // A picture: w x h greys row by row, one byte each, 0-15. Any other value (clear_pixel) leaves what is there.
    static constexpr uint8_t clear_pixel = 0xFF;
    void image(int x, int y, int w, int h, const uint8_t *greys) {
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                if (const uint8_t grey = greys[j * w + i]; grey <= 15) pixel(x + i, y + j, grey);
    }
    uint8_t *data() { return pixels_; }

private:
    uint8_t *pixels_;
};
[[noreturn]] void fatal(const char *reason);

// A MIDI message as on_midi receives it (ENAGA_EVENT_MIDI): running status expanded, a note on with velocity 0
// turned into a note off. Sending: <enaga/midi.hpp>.
struct MidiMessage {
    uint8_t status = 0, data1 = 0, data2 = 0;
    int port = 0;                             // ENAGA_MIDI_DIN or ENAGA_MIDI_USB
    enum Type : uint8_t {
        note_off = 0x80, note_on = 0x90, poly_pressure = 0xA0, control_change = 0xB0, program_change = 0xC0,
        channel_pressure = 0xD0, pitch_bend = 0xE0, system = 0xF0
    };
    Type type() const { return Type(status < 0xF0 ? status & 0xF0 : 0xF0); }
    int channel() const { return status & 0x0F; }   // 0-15, for channel messages
    int note() const { return data1; }
    int velocity() const { return data2; }
    int controller() const { return data1; }
    int value() const { return data2; }
    int program() const { return data1; }
    int pressure() const { return type() == channel_pressure ? data1 : data2; }
    int bend() const { return (data1 | data2 << 7) - 8192; }   // -8192..8191
};

class App {
public:
    virtual ~App() = default;
    virtual bool init() { return true; }
    virtual void update(uint32_t ms) { (void)ms; }
    virtual void draw(Canvas &canvas) { (void)canvas; }
    virtual void stop() {}
    virtual void on_key(int key, bool down) { (void)key; (void)down; }   // key: enaga_key or bit number
    virtual void on_encoder(int encoder, int delta) { (void)encoder; (void)delta; }
    virtual void on_pad(int pad, unsigned pressure) { (void)pad; (void)pressure; }   // every raw reading, 0-16383
    virtual void on_pad_press(int pad, int velocity) { (void)pad; (void)velocity; }   // velocity 1-127
    virtual void on_pad_release(int pad) { (void)pad; }
    virtual void on_pad_pressure(int pad, int pressure) { (void)pad; (void)pressure; }   // 0-127, while held
    // MIDI in (main context, also while the Enaga menu is open): every message but SysEx, which comes to
    // on_midi_sysex in chunks (the first starts with F0; `end` on the last, which ends with F7 unless it was cut).
    virtual void on_midi(const MidiMessage &message) { (void)message; }
    // The clock's transport (<enaga/clock.hpp>): ENAGA_TRANSPORT_START, _STOP, _CONTINUE or _LOCATE, at a position
    // in ticks. Main context.
    virtual void on_transport(int what, uint32_t position) { (void)what; (void)position; }
    virtual void on_midi_sysex(int port, const uint8_t *data, uint32_t bytes, bool start, bool end) {
        (void)port; (void)data; (void)bytes; (void)start; (void)end;
    }
    // The card: true when one was inserted and mounted, false when it was removed (or an inserted one cannot be
    // used). Open files from before a removal are dead: close them (<enaga/files.hpp>).
    virtual void on_card(bool usable) { (void)usable; }
    // Audio context: see enaga_app_t::audio. Interleaved stereo, `frames` frames.
    virtual void audio(const float *in, float *out, uint32_t frames) {
        (void)in;
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
    }
};

namespace detail {
inline int init(void *app) { return static_cast<App *>(app)->init() ? 0 : -1; }
inline void update(void *app, uint32_t ms) { static_cast<App *>(app)->update(ms); }
inline void draw(void *app, uint8_t *pixels) {
    Canvas canvas(pixels);
    static_cast<App *>(app)->draw(canvas);
}
inline void stop(void *app) { static_cast<App *>(app)->stop(); }
inline void event(void *app, const enaga_event_t *e) {
    App *a = static_cast<App *>(app);
    enaga::detail::event_ms = e->ms;
    if (e->type == ENAGA_EVENT_KEY) a->on_key(e->id, e->value != 0);
    else if (e->type == ENAGA_EVENT_ENCODER) a->on_encoder(e->id, e->value);
    else if (e->type == ENAGA_EVENT_PAD) a->on_pad(e->id, unsigned(e->value));
    else if (e->type == ENAGA_EVENT_PAD_PRESS) a->on_pad_press(e->id, e->value);
    else if (e->type == ENAGA_EVENT_PAD_RELEASE) a->on_pad_release(e->id);
    else if (e->type == ENAGA_EVENT_PAD_PRESSURE) a->on_pad_pressure(e->id, e->value);
    else if (e->type == ENAGA_EVENT_CARD) a->on_card(e->value > 0);
    else if (e->type == ENAGA_EVENT_TRANSPORT) a->on_transport(e->id, uint32_t(e->value));
    else if (e->type == ENAGA_EVENT_MIDI) {
        MidiMessage m;
        m.status = uint8_t(e->value);
        m.data1 = uint8_t(e->value >> 8);
        m.data2 = uint8_t(e->value >> 16);
        m.port = e->id;
        a->on_midi(m);
    }
}
inline void midi_sysex(void *app, uint32_t port, const uint8_t *data, uint32_t bytes, uint32_t flags) {
    static_cast<App *>(app)->on_midi_sysex(int(port), data, bytes, (flags & ENAGA_SYSEX_START) != 0,
                                           (flags & ENAGA_SYSEX_END) != 0);
}
inline void audio(void *app, const float *in, float *out, uint32_t frames) {
    static_cast<App *>(app)->audio(in, out, frames);
}

template <class T> const enaga_app_t *bind(const char *name) {
    static T instance;
    static const enaga_app_t table = {ENAGA_ABI_VERSION, sizeof(enaga_app_t), name, static_cast<App *>(&instance),
                                      &detail::init, &detail::update, &detail::draw, &detail::stop,
                                      &detail::event, &detail::audio, &detail::midi_sysex};
    return &table;
}
}  // namespace detail

}  // namespace enaga

// Defines the app: Type derives from enaga::App and is default-constructible. Enaga's menu shows the
// package name; the table's name (the type name) is what the app reports at run time.
#define ENAGA_APP(Type) \
    extern "C" const enaga_app_t *enaga_app_main(void) { return ::enaga::detail::bind<Type>(#Type); }
