// Enaga DSP: delay lines, a stereo delay, a chorus, a reverb, a flanger, a phaser, a tremolo (and auto-pan)
// and a saturator. Provisional until 1.0.
//
// Buffers come from the app heap: construct these in init() (or as members of an object made there), not in
// the audio callback. Lengths are rounded up to a power of two so reads wrap with a mask.
#pragma once

#include <enaga/dsp/filter.hpp>
#include <enaga/dsp/math.hpp>

namespace enaga::dsp {

class DelayLine {
public:
    DelayLine() = default;
    explicit DelayLine(uint32_t max_samples) { allocate(max_samples); }

    void allocate(uint32_t max_samples) {
        uint32_t size = enaga_delay_size(max_samples);
        enaga_delay_init(&state_, memory_.allocate(size), size);
    }
    uint32_t capacity() const { return enaga_delay_capacity(&state_); }

    void write(float x) { enaga_delay_write(&state_, x); }
    float tap(uint32_t delay) const { return enaga_delay_tap(&state_, delay); }   // 0 = the last write
    float tap_linear(float delay) const { return enaga_delay_tap_linear(&state_, delay); }   // 0 to capacity()
    // Blocks: read n taps as samples 0..n-1 of a block whose writes follow (delay >= n - 1), then write the block.
    void read(uint32_t delay, float *out, int n) const { enaga_delay_read(&state_, delay, out, n); }
    void write(const float *in, int n) { enaga_delay_write_block(&state_, in, n); }
    // A modulated block read: out[i] = tap_linear(delay[i]) at sample i, every delay[i] >= i.
    void read_linear(const float *delay, float *out, int n) const { enaga_delay_read_linear(&state_, delay, out, n); }

    enaga_delay_line state_{};     // public, for C code working on the same line

private:
    Memory memory_;
};

// A stereo delay: time, feedback through a low-pass (tone), and an optional ping-pong between the channels.
// The delay time glides to new settings, so changing it bends the pitch like tape instead of clicking.
// enaga_stereo_delay_*: block functions.
class StereoDelay {
public:
    void init(float max_seconds, float sample_rate) {
        enaga_stereo_delay_init(&state_, memory_.allocate(enaga_stereo_delay_memory(max_seconds, sample_rate)),
                                max_seconds, sample_rate);
    }
    // seconds; feedback 0-0.95; tone 0 (dark) to 1 (bright); ping_pong crosses the feedback.
    void set(float seconds, float feedback, float tone, bool ping_pong) {
        enaga_stereo_delay_set(&state_, seconds, feedback, tone, ping_pong);
    }
    // Adds mix x the wet signal to out_l / out_r; frames of in_l / in_r feed it.
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n, float mix) {
        enaga_stereo_delay_process(&state_, in_l, in_r, out_l, out_r, n, mix);
    }

    enaga_stereo_delay state_{};

private:
    Memory memory_;
};

// A chorus: each channel through a delay of about 8 ms swept by a sine, the channels a quarter turn apart, so a
// mono input comes out wide. enaga_chorus_*: block functions.
class Chorus {
public:
    void init(float sample_rate) {
        enaga_chorus_init(&state_, memory_.allocate(enaga_chorus_memory(sample_rate)), sample_rate);
    }
    // sweep_hz: the sweep's rate; depth 0-1 (up to +-5 ms).
    void set(float sweep_hz, float depth) { enaga_chorus_set(&state_, sweep_hz, depth); }
    // Adds mix x the chorused input to out_l / out_r; out may be in.
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n, float mix) {
        enaga_chorus_process(&state_, in_l, in_r, out_l, out_r, n, mix);
    }

    enaga_chorus state_{};

private:
    Memory memory_;
};

// A reverb: four Schroeder all-passes into an eight-line feedback delay network (Hadamard mixing), each line
// damped by a low-pass and scaled for the decay time. The network's lengths are fixed; DECAY sets how long it
// rings. enaga_reverb_*: block functions.
class Reverb {
public:
    static constexpr int kLines = ENAGA_REVERB_LINES;

    void init(float sample_rate) {
        enaga_reverb_init(&state_, memory_.allocate(enaga_reverb_memory(sample_rate)), sample_rate);
    }
    // decay_s: time to fall 60 dB (0.2-30); damping 0 (bright) to 1 (dark).
    void set(float decay_s, float damping) { enaga_reverb_set(&state_, decay_s, damping); }
    // Adds mix x the reverb of in_l + in_r to out_l / out_r.
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n, float mix) {
        enaga_reverb_process(&state_, in_l, in_r, out_l, out_r, n, mix);
    }

    enaga_reverb state_{};

private:
    Memory memory_;
};

// A flanger: each channel through a short delay (0.5-10 ms) swept by a sine, fed back, the channels a quarter turn
// apart. enaga_flanger_*: block functions.
class Flanger {
public:
    void init(float sample_rate) {
        enaga_flanger_init(&state_, memory_.allocate(enaga_flanger_memory(sample_rate)), sample_rate);
    }
    // sweep_hz 0-20; delay_ms 0.5-10, the centre of the sweep; depth 0-1, how far it swings (the delay stays over
    // 0.4 ms); feedback -0.95 to 0.95 (negative: hollower).
    void set(float sweep_hz, float delay_ms, float depth, float feedback) {
        enaga_flanger_set(&state_, sweep_hz, delay_ms, depth, feedback);
    }
    // Adds mix x the flanged input to out_l / out_r; out may be in (then mix 1 makes the deepest notches).
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n, float mix) {
        enaga_flanger_process(&state_, in_l, in_r, out_l, out_r, n, mix);
    }

    enaga_flanger state_{};

private:
    Memory memory_;
};

// A phaser: 2-12 first-order all-passes swept together by a sine between two frequencies, with feedback, the
// channels a quarter turn apart. Each pair of stages makes one notch. enaga_phaser_*: block functions.
class Phaser {
public:
    explicit Phaser(float sample_rate = 48000.0f) { enaga_phaser_init(&state_, sample_rate); }
    // sweep_hz 0-20; low_hz to high_hz, the sweep's range; feedback -0.9 to 0.9; stages 2-12, even.
    void set(float sweep_hz, float low_hz, float high_hz, float feedback, int stages = 4) {
        enaga_phaser_set(&state_, sweep_hz, low_hz, high_hz, feedback, stages);
    }
    // Adds mix x the phased input to out_l / out_r; out may be in (then mix 1 makes the deepest notches).
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n, float mix) {
        enaga_phaser_process(&state_, in_l, in_r, out_l, out_r, n, mix);
    }

    enaga_phaser state_{};
};

// A tremolo, or an auto-pan: the level swept by a sine (squared off by `shape`), the right channel `spread` of a
// turn behind the left. spread 0 is a tremolo, 0.5 an auto-pan. enaga_tremolo_*: block functions.
class Tremolo {
public:
    Tremolo() { enaga_tremolo_init(&state_); }
    // rate_hz 0-40; depth 0-1 (1 reaches silence); shape 0 (sine) to 1 (nearly square); spread 0-1.
    void set(float rate_hz, float depth, float shape = 0.0f, float spread = 0.0f, float sample_rate = 48000.0f) {
        enaga_tremolo_set(&state_, rate_hz, depth, shape, spread, sample_rate);
    }
    // out = in x the sweep's gain; out may be in.
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n) {
        enaga_tremolo_process(&state_, in_l, in_r, out_l, out_r, n);
    }

    enaga_tremolo state_{};
};

// A saturator: tanh with drive into it and a bias for asymmetry (even harmonics, as a valve or tape), the DC that
// makes taken out, the level kept (full scale in, full scale out), and the dry signal mixed back.
// enaga_saturator_*: block functions.
class Saturator {
public:
    explicit Saturator(float sample_rate = 48000.0f) { enaga_saturator_init(&state_, sample_rate); }
    // drive_db 0-40; bias 0-1; mix 0 (dry) to 1.
    void set(float drive_db, float bias = 0.0f, float mix = 1.0f) { enaga_saturator_set(&state_, drive_db, bias, mix); }
    // out = the saturated input; out may be in.
    void process(const float *in_l, const float *in_r, float *out_l, float *out_r, int n) {
        enaga_saturator_process(&state_, in_l, in_r, out_l, out_r, n);
    }

    enaga_saturator state_{};
};

}  // namespace enaga::dsp
