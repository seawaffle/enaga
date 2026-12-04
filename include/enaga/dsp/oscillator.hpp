// Enaga DSP: band-limited oscillators. Provisional until 1.0.
//
// Saw and pulse are PolyBLEP-corrected (aliasing well down at the pitches of a keyboard instrument);
// triangle and sine are naive, their harmonics falling fast enough. The frequency is given per call as dt, the
// cycles per sample, with its reciprocal (the caller computes 1 / dt at control rate so nothing here divides).
#pragma once

#include <enaga/dsp/math.hpp>

namespace enaga::dsp {

enum class Wave : uint8_t { saw, pulse, triangle, sine, square };   // square: plain, not band-limited

class Oscillator {
public:
    float phase() const { return enaga_oscillator_phase(&state_); }
    void reset(float phase = 0.0f) { enaga_oscillator_reset(&state_, phase); }

    // Adds level x the waveform to out[0..n), advancing the phase. dt in [0, 0.5): 0 holds the phase (reset(phase)
    // pins it); pulse and square width 0.05-0.95.
    // A block function (enaga_oscillator_add).
    void render_add(float *out, int n, Wave wave, float dt, float inv_dt, float level, float width = 0.5f) {
        enaga_oscillator_add(&state_, out, n, int(wave), dt, inv_dt, level, width);
    }
    // Moves the phase on as render_add would, silently (a muted sync master).
    void advance(int n, float dt) { enaga_oscillator_advance(&state_, n, dt); }
    // Hard sync to master, which is read and not moved on (render this first): enaga_oscillator_sync_add. carry
    // holds a sample between blocks (zero it at the note's start).
    void sync_add(float *out, int n, const Oscillator &master, float master_dt, float master_inv_dt, float &carry,
                  Wave wave, float dt, float inv_dt, float level, float width = 0.5f) {
        enaga_oscillator_sync_add(&state_, &carry, &master.state_, master_dt, master_inv_dt, out, n, int(wave), dt,
                                  inv_dt, level, width);
    }
    // Adds level x a table the app fills: 2^bits samples of a cycle and a guard sample equal to the first
    // (enaga_wavetable_add). dt in (-0.5, 0.5).
    void table_add(float *out, int n, const float *table, int bits, float dt, float level) {
        enaga_wavetable_add(&state_, table, bits, out, n, dt, level);
    }
    // Two tables of one size crossfaded by morph (0 = a, 1 = b): enaga_wavetable_morph_add.
    void morph_add(float *out, int n, const float *a, const float *b, int bits, float morph, float dt, float level) {
        enaga_wavetable_morph_add(&state_, a, b, bits, morph, out, n, dt, level);
    }

    enaga_oscillator state_{};     // public, for C code working on the same oscillator
};

static_assert(int(Wave::saw) == ENAGA_WAVE_SAW && int(Wave::pulse) == ENAGA_WAVE_PULSE &&
              int(Wave::triangle) == ENAGA_WAVE_TRIANGLE && int(Wave::sine) == ENAGA_WAVE_SINE &&
              int(Wave::square) == ENAGA_WAVE_SQUARE);

}  // namespace enaga::dsp
