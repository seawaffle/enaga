// Cache check app (tests/test_cache.py): eight delay rings of 64 KiB written and read together, as a reverb's
// lines are, twice over. rings_together carves its eight from one block, so they sit 64 KiB apart (one way of L2)
// and every write head falls in the same L2 set; rings_apart allocates each ring on its own, so the heap staggers
// them (runtime/runtime.cpp). Both run in every audio block; the test compares their cache misses.
#include <enaga/app.hpp>

constexpr int kRings = 8;
constexpr uint32_t kSize = 16384;                // floats: 64 KiB
constexpr uint32_t kDelay = 1000;                // frames back from the write head

float *g_together[kRings];
float *g_apart[kRings];                          // read by the test: their addresses
uint32_t g_head;

// Every ring each sample, as a feedback delay network's lines are (the matrix needs them all at once).
__attribute__((always_inline)) static inline float rings_pass(float *const *rings, const float *in, uint32_t frames) {
    float sum = 0.0f;
    for (uint32_t i = 0; i < frames; i++) {
        uint32_t at = (g_head + i) & (kSize - 1), back = (at - kDelay) & (kSize - 1);
        float mix = 0.0f;
        for (int r = 0; r < kRings; r++) mix += rings[r][back];
        for (int r = 0; r < kRings; r++) rings[r][at] = in[2 * i] * 0.5f + mix * 0.1f;
        sum += mix;
    }
    return sum;
}

extern "C" __attribute__((noinline)) float rings_together(const float *in, uint32_t frames) {
    return rings_pass(g_together, in, frames);
}

extern "C" __attribute__((noinline)) float rings_apart(const float *in, uint32_t frames) {
    return rings_pass(g_apart, in, frames);
}

class Rings : public enaga::App {
public:
    bool init() override {
        float *block = new float[kRings * kSize]();
        for (int r = 0; r < kRings; r++) g_together[r] = block + r * kSize;
        for (int r = 0; r < kRings; r++) g_apart[r] = new float[kSize]();
        return true;
    }
    void audio(const float *in, float *out, uint32_t frames) override {
        float a = rings_together(in, frames), b = rings_apart(in, frames);
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = (a + b) * 0.0f;
        g_head = (g_head + frames) & (kSize - 1);
    }
};

ENAGA_APP(Rings)
