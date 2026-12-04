// Load figures check app (tests/test_load.py): the audio callback spins for a set amount of work, light at first,
// heavier after STEP 1, and STEP 2 runs 20 blocks far over budget. update() records what the host reports.
#include <enaga/app.hpp>

volatile uint32_t g_work = 4000;                 // spin iterations a block
volatile uint32_t g_stall_blocks;                // blocks still to run over budget
volatile uint32_t g_last, g_average, g_max, g_peak, g_overruns, g_updates;
volatile uint32_t g_sink;

class Load : public enaga::App {
public:
    void update(uint32_t) override {
        g_last = enaga::audio_load();
        g_average = enaga::audio_load_average();
        g_max = enaga::audio_load_max(true);     // the highest since the last update
        g_peak = enaga::audio_load_peak();
        g_overruns = enaga::audio_overruns();
        g_updates = g_updates + 1;
    }
    void on_key(int key, bool down) override {
        if (!down) return;
        if (key == 32) g_work = 12000;           // STEP 1: about three times the work
        if (key == 33) g_stall_blocks = 20;      // STEP 2
    }
    void audio(const float *, float *out, uint32_t frames) override {
        uint32_t n = g_work, acc = 0;
        if (g_stall_blocks) { n = 400000; g_stall_blocks = g_stall_blocks - 1; }
        for (uint32_t i = 0; i < n; i++) acc = acc * 1664525u + 1013904223u;
        g_sink = acc;
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
    }
};

ENAGA_APP(Load)
