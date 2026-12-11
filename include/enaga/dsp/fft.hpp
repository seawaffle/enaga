// Enaga DSP: a real FFT, for spectra (an analyser, a tuner) and work in the frequency domain. Provisional until
// 1.0.
//
//     enaga::dsp::Fft fft_;                                 // in init(): its table comes from the app heap
//     fft_.init(1024);
//     enaga::dsp::Fft::hann(window_, 1024);                 // once
//     for (int i = 0; i < 1024; i++) frame_[i] = window_[i] * recent_[i];
//     fft_.forward(frame_, spectrum_);                      // 1024 floats: see forward()
//     enaga::dsp::Fft::magnitudes(spectrum_, levels_, 1024);   // 513 bins, 0 Hz to half the rate
#pragma once

#include <enaga/dsp.h>
#include <enaga/dsp/math.hpp>

namespace enaga::dsp {

// A real FFT of a power-of-two size, 16 to 4096. Bin k is k x rate / size Hz. enaga_fft_*: block functions.
class Fft {
public:
    // In init(); false (and nothing allocated) if size isn't a power of two from 16 to 4096.
    bool init(int size) {
        if (size < ENAGA_FFT_MIN || size > ENAGA_FFT_MAX || (size & (size - 1))) return false;
        return enaga_fft_init(&state_, memory_.allocate(enaga_fft_memory(size)), size) == 0;
    }
    int size() const { return state_.size; }
    // size samples to their spectrum, unscaled: out[0] is bin 0 (DC) and out[1] bin size / 2, both real; then
    // out[2k], out[2k + 1] are bin k's real and imaginary parts, k from 1 to size / 2 - 1. out may be in.
    void forward(const float *in, float *out) const { enaga_fft_forward(&state_, in, out); }
    // The other way: inverse(forward(x)) gives x back. out may be in.
    void inverse(const float *in, float *out) const { enaga_fft_inverse(&state_, in, out); }
    // A spectrum's size / 2 + 1 magnitudes. A sine of amplitude a gives a x size / 2 at its bin (a x size / 4
    // through a Hann window).
    static void magnitudes(const float *spectrum, float *out, int size) { enaga_fft_magnitudes(spectrum, out, size); }
    // A periodic Hann window of n points: w[i] = sin^2(pi i / n). Half-overlapped frames of it add to 1.
    static void hann(float *w, int n) { enaga_hann_window(w, n); }

    enaga_fft state_{};

private:
    Memory memory_;
};

}  // namespace enaga::dsp
