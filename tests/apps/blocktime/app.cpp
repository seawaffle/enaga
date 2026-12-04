// Block-timed input check app (tests/test_block_input.py): silent until STEP 1, then a ramp counted in frames, so
// the block a press lands in shows in the sound. SPIN sets how long audio() spins; tests/apps/blocktime_heavy
// builds the same app with a far longer one.
#include <enaga/app.hpp>

#ifndef SPIN
#define SPIN 100
#endif

volatile uint32_t g_sink;
volatile uint32_t g_blocks;                     // audio() calls so far
volatile uint32_t g_key_block;                  // g_blocks when STEP 1 reached on_key
volatile uint32_t g_first_block;                // the first block that played

class BlockTime : public enaga::App {
public:
    void on_key(int key, bool down) override {
        if (key == 32 && down && !playing_) {
            g_key_block = g_blocks;
            playing_ = true;
        }
    }
    void audio(const float *, float *out, uint32_t frames) override {
        uint32_t acc = 0;
        for (uint32_t i = 0; i < SPIN; i++) acc = acc * 1664525u + 1013904223u;
        g_sink = acc;
        if (playing_ && !g_first_block) g_first_block = g_blocks;
        g_blocks = g_blocks + 1;
        for (uint32_t i = 0; i < frames; i++) {
            float v = playing_ ? float(frame_++ % 1000) * 0.0005f + 0.1f : 0.0f;
            out[2 * i] = out[2 * i + 1] = v;
        }
    }

private:
    volatile bool playing_ = false;
    uint32_t frame_ = 0;
};

ENAGA_APP(BlockTime)
