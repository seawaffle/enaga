// An app in a web page (tools/web.py): the stand-in host (host.cpp) run in real time, as WebAssembly inside an
// AudioWorklet. website/static/try/engine.mjs calls what is exported here; the app's own code is the same source as on a unit.
//
// One thread runs everything, as the unit's one core does: web_block() is an audio block, then a pass of Enaga's
// main loop (firmware/kernel/main.c): a file request, update(), and draw() every 50 ms (or as frame_rate says). Time is the audio's: ms
// counts blocks, so a run with the same input gives the same samples. What the stand-in host leaves out and a page
// needs is filled in here: text (the firmware's own drawing, firmware/hal/gfx.c, linked in), lights, transport events,
// and log and fatal (the page's). A worker job still runs to its end inside worker_start, so a long one stops the sound.
#include <enaga/app.hpp>
#include <enaga/testing.hpp>

#include <cstring>
#include <deque>
#include <string>
#include <vector>

#ifdef __wasm__
#define PAGE(name) __attribute__((import_module("page"), import_name(#name)))
#define EXPORT(name) __attribute__((export_name(#name)))
#else                                                     // the PC build the tests compare with (tests/web/native.cpp)
#define PAGE(name)
#define EXPORT(name)
#endif

extern "C" {
PAGE(log) void page_log(const char *text);
PAGE(fatal) [[noreturn]] void page_fatal(const char *reason);   // throws, so the app's code never goes on
PAGE(midi) void page_midi(const uint8_t *data, uint32_t bytes);

const enaga_app_t *enaga_app_main(void);

// firmware/hal/gfx.c, and the display driver it calls, which nothing here uses.
extern uint8_t canvas[ENAGA_SCREEN_W * ENAGA_SCREEN_H];
void gfx_text(int x, int y, const char *s, uint8_t grey);
void gfx_text_scaled(int x, int y, const char *s, uint8_t grey, int scale);
int oled_flush(const uint8_t *) { return 0; }
int oled_dma_start(const uint8_t *) { return 0; }
int oled_dma_poll(void) { return 0; }
void oled_dma_finish(void) {}
}

namespace enaga::testing { enaga_host_t &host_table(); }   // host.cpp: the table enaga::host() gives

namespace {

namespace stand_in = enaga::testing;

const enaga_app_t *g_app = nullptr;
float g_in[2 * ENAGA_BLOCK_FRAMES], g_out[2 * ENAGA_BLOCK_FRAMES];
uint8_t g_leds[ENAGA_LED_COUNT][3];
uint64_t g_blocks = 0;
uint32_t g_drawn = 0, g_last_draw = 0, g_frame_ms = 1000u / ENAGA_FRAME_RATE;
std::deque<enaga_event_t> g_transport;
int32_t (*g_clock_control)(uint32_t, int32_t);

uint32_t now() { return uint32_t(g_blocks * ENAGA_BLOCK_FRAMES * 1000u / ENAGA_SAMPLE_RATE); }

void event(uint32_t type, uint32_t id, int32_t value) {
    const enaga_event_t e = {uint16_t(type), uint16_t(id), value, now()};
    if (g_app && g_app->event) g_app->event(g_app->context, &e);
}

// The stand-in's clock, with the transport events the kernel's sends (firmware/kernel/clock.c), in the next pass.
int32_t clock_control(uint32_t command, int32_t value) {
    enaga_clock_state_t state;
    enaga::host().clock_state(&state);
    const bool running = state.running;
    if (int32_t result = g_clock_control(command, value)) return result;
    auto tell = [](enaga_transport what, uint32_t at) {
        g_transport.push_back({ENAGA_EVENT_TRANSPORT, uint16_t(what), int32_t(at), now()});
    };
    if (command == ENAGA_CLOCK_START) tell(ENAGA_TRANSPORT_START, 0);
    else if (command == ENAGA_CLOCK_STOP && running) tell(ENAGA_TRANSPORT_STOP, state.position);
    else if (command == ENAGA_CLOCK_CONTINUE && !running) tell(ENAGA_TRANSPORT_CONTINUE, state.position);
    else if (command == ENAGA_CLOCK_LOCATE) tell(ENAGA_TRANSPORT_LOCATE, uint32_t(value));
    return 0;
}

void set_up_host() {
    enaga_host_t &h = stand_in::host_table();
    h.log = [](const char *text) { page_log(text); };
    h.fatal = [](const char *reason) { page_fatal(reason); };
    h.text = [](uint8_t *target, int x, int y, const char *text, uint8_t grey) {
        if (target == canvas) gfx_text(x, y, text, grey);
    };
    h.text_scaled = [](uint8_t *target, int x, int y, const char *text, uint8_t grey, uint32_t scale) {
        if (target == canvas && scale - 1u < ENAGA_TEXT_SCALE_MAX) gfx_text_scaled(x, y, text, grey, int(scale));
    };
    h.frame_rate = [](uint32_t fps) {
        if (fps < ENAGA_FRAME_RATE || fps > ENAGA_FRAME_RATE_MAX) return int32_t(-1);
        g_frame_ms = 1000u / fps;
        return int32_t(0);
    };
    h.led = [](uint32_t led, uint32_t red, uint32_t green, uint32_t blue) {
        if (led >= ENAGA_LED_COUNT) return;
        const uint32_t levels[3] = {red, green, blue};
        for (int i = 0; i < 3; i++) g_leds[led][i] = uint8_t(levels[i] < ENAGA_LED_MAX ? levels[i] : ENAGA_LED_MAX);
    };
    h.midi_send = [](uint32_t, const uint8_t *data, uint32_t bytes) {
        page_midi(data, bytes);
        return int32_t(0);
    };
    g_clock_control = h.clock_control;
    h.clock_control = clock_control;
}

}  // namespace

extern "C" {

// Memory for the page to write into: a file's path or contents.
EXPORT(web_alloc) void *web_alloc(uint32_t bytes) { return ::operator new(bytes); }
EXPORT(web_free) void web_free(void *p) { ::operator delete(p); }
// A file on the card, before web_start or while the app runs.
EXPORT(web_put_file) void web_put_file(const char *path, const uint8_t *data, uint32_t bytes) {
    stand_in::card_file(path, std::vector<uint8_t>(data, data + bytes));
}

// 0, or -1 when init() failed.
EXPORT(web_start) int32_t web_start(void) {
    set_up_host();
    stand_in::insert_card();
    const enaga_app_t *app = enaga_app_main();
    if (app->init && app->init(app->context) != 0) return -1;
    g_app = app;
    return 0;
}
EXPORT(web_stop) void web_stop(void) {
    if (g_app && g_app->stop) g_app->stop(g_app->context);
    g_app = nullptr;
}

EXPORT(web_in) float *web_in(void) { return g_in; }              // the next block's input, interleaved stereo
EXPORT(web_out) const float *web_out(void) { return g_out; }     // the last block's output
EXPORT(web_canvas) const uint8_t *web_canvas(void) { return canvas; }
EXPORT(web_leds) const uint8_t *web_leds(void) { return g_leds[0]; }
EXPORT(web_drawn) uint32_t web_drawn(void) { return g_drawn; }   // draws so far: the canvas is new when it changes

EXPORT(web_block) void web_block(void) {
    if (!g_app) {
        std::memset(g_out, 0, sizeof g_out);
        return;
    }
    stand_in::set_ms(now());
    if (g_app->audio) g_app->audio(g_app->context, g_in, g_out, ENAGA_BLOCK_FRAMES);
    for (float &x : g_out) x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x == x ? x : 0.0f;   // as audio.c: NaN is silent
    g_blocks++;
    stand_in::set_ms(now());
    while (!g_transport.empty()) {
        const enaga_event_t e = g_transport.front();
        g_transport.pop_front();
        if (g_app->event) g_app->event(g_app->context, &e);
    }
    if (g_app->update) g_app->update(g_app->context, now());
    stand_in::run_files(1);
    if (now() - g_last_draw >= g_frame_ms || !g_drawn) {
        g_last_draw = now();
        if (g_app->draw) g_app->draw(g_app->context, canvas);
        g_drawn++;
    }
}

EXPORT(web_key) void web_key(uint32_t key, int32_t down) { event(ENAGA_EVENT_KEY, key, down ? 1 : 0); }
EXPORT(web_turn) void web_turn(uint32_t encoder, int32_t detents) { event(ENAGA_EVENT_ENCODER, encoder, detents); }
EXPORT(web_pad) void web_pad(uint32_t pad, int32_t velocity) {    // 1-127 presses, 0 releases
    event(velocity ? ENAGA_EVENT_PAD_PRESS : ENAGA_EVENT_PAD_RELEASE, pad, velocity);
}
EXPORT(web_midi) void web_midi(uint32_t status, uint32_t data1, uint32_t data2) {
    event(ENAGA_EVENT_MIDI, ENAGA_MIDI_USB, int32_t(status | data1 << 8 | data2 << 16));
}

}  // extern "C"
