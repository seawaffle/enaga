// Enaga DSP: samples in memory and their player, and rate conversion (the C functions in <enaga/dsp.h>). The
// sample format functions (enaga_pcm_to_float, enaga_pcm_to_int16, enaga_int16_to_float, enaga_float_to_int16)
// are called as they are. <enaga/wav.hpp>'s Loader fills a Sample from a WAV file.
//
//     enaga::dsp::Sample kick_;                             // loaded in init(), or by wav::Loader
//     enaga::dsp::SamplePlayer voice_;
//     voice_.start(kick_);                                  // on a pad
//     voice_.render_add(left, right, frames, kick_.rate_for(0.0f), 0.8f, 0.8f);   // in audio()
//
//     enaga::dsp::Resampler left, right;                    // in init(): the table comes from the app heap
//     left.init(wav.rate, ENAGA_SAMPLE_RATE);
//     right.init(left);                                     // the same rates: shares left's table
//     int used, made = left.process(in, n, out, room, used);
#pragma once

#include <type_traits>

#include <enaga/dsp.h>
#include <enaga/dsp/math.hpp>

#include <new>

namespace enaga::dsp {

// A sample in memory: frames of float (or int16: allocate's last argument), mono or stereo interleaved, at a rate.
// Owns its frames; not copyable.
class Sample {
public:
    Sample() = default;
    Sample(const Sample &) = delete;
    Sample &operator=(const Sample &) = delete;
    ~Sample() { release(); }

    // Room for `frames` frames of `channels` (1 or 2) at `rate` Hz, zeroed; false (and empty) if the heap has no
    // room, rather than stopping the app as new would. Main context. int16: as int16 (data16(), x / 32768), half
    // the memory of float, for long samples; data() is then nullptr.
    bool allocate(uint32_t frames, uint32_t channels, uint32_t rate, bool int16 = false) {
        release();
        if (channels < 1 || channels > 2 || frames > 0x0FFFFFFFu / channels) return false;   // over 1 GiB
        std::size_t count = std::size_t(frames) * channels;
        if (int16) {
            int16_t *data = new (std::nothrow) int16_t[count];
            if (!data) return false;
            for (std::size_t i = 0; i < count; i++) data[i] = 0;
            state_ = {nullptr, frames, channels, rate, data};
            return true;
        }
        float *data = new (std::nothrow) float[count];
        if (!data) return false;
        for (std::size_t i = 0; i < count; i++) data[i] = 0.0f;
        state_ = {data, frames, channels, rate, nullptr};
        return true;
    }
    void release() {
        delete[] state_.data;
        delete[] state_.data16;
        state_ = {nullptr, 0, 1, 48000, nullptr};
    }

    float *data() { return state_.data; }                 // frame i: data()[i], or [2 i] and [2 i + 1]; float only
    const float *data() const { return state_.data; }
    int16_t *data16() { return state_.data16; }           // the same, for an int16 sample; nullptr for float
    const int16_t *data16() const { return state_.data16; }
    bool int16() const { return state_.data16 != nullptr; }
    uint32_t frames() const { return state_.frames; }
    uint32_t channels() const { return state_.channels; }
    uint32_t rate() const { return state_.rate; }
    bool empty() const { return state_.frames == 0; }
    void set_frames(uint32_t frames) { state_.frames = frames < state_.frames ? frames : state_.frames; }   // shortens
    // The player's rate for a pitch offset in semitones, at output rate `out_rate` (0 semitones: the sample as
    // recorded).
    float rate_for(float semitones, float out_rate = 48000.0f) const {
        return enaga_semitones(semitones) * float(state_.rate) * enaga_reciprocal(out_rate);
    }
    // For C functions (enaga_sample_player_start...): the Sample owns the frames, so it is read-only here.
    const enaga_sample *state() const { return &state_; }

private:
    enaga_sample state_{nullptr, 0, 1, 48000, nullptr};
};

// Plays a Sample: enaga_sample_player. One voice; the Sample must outlive its playing.
class SamplePlayer {
public:
    enum Loop { off = ENAGA_LOOP_OFF, forward = ENAGA_LOOP_FORWARD, ping_pong = ENAGA_LOOP_PING_PONG };

    // From the start (or the end, reversed) of the sample, or of frames [start, end); no loop.
    void start(const Sample &sample, bool reverse = false) { start(sample, 0, 0, reverse); }
    void start(const Sample &sample, uint32_t start, uint32_t end, bool reverse = false) {
        enaga_sample_player_start(&state_, sample.state(), start, end, reverse ? 1 : 0);
    }
    // start(sample, frame) would take the frame as `reverse`: give the range, start(sample, frame, 0).
    template <class T> requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
    void start(const Sample &, T) = delete;
    // Loops between frames loop_start and loop_end once the playing reaches them; set_loop(off) at a note's release
    // lets it play out to its end.
    void set_loop(Loop mode, uint32_t loop_start, uint32_t loop_end) {
        state_.loop = mode;
        state_.loop_start = loop_start;
        state_.loop_end = loop_end;
    }
    void set_loop(Loop mode) { state_.loop = mode; }
    void stop() { state_.active = 0; }
    bool active() const { return state_.active != 0; }
    float position() const { return float(state_.position) * (1.0f / 4294967296.0f); }   // in frames

    // enaga_sample_player_render: raw frames (a mono sample into left only), zeros after the end.
    int render(float *left, float *right, int n, float rate) {
        return enaga_sample_player_render(&state_, left, right, n, rate);
    }
    // enaga_sample_player_render_add: mixed in with gains that glide from the last block's.
    int render_add(float *left, float *right, int n, float rate, float gain_l, float gain_r) {
        return enaga_sample_player_render_add(&state_, left, right, n, rate, gain_l, gain_r);
    }

    // For C functions on the same player. Of enaga_sample_player's fields, position, loop, loop_start, loop_end and
    // active are the interface; the others may change in any release.
    enaga_sample_player *state() { return &state_; }
    const enaga_sample_player *state() const { return &state_; }

private:
    enaga_sample_player state_{};
};

// Plays a Sample at a speed and a pitch of its own: slower without going lower, or higher without getting
// shorter. Overlapping grains, each lined up with the last by searching for the best match (WSOLA), so sustained
// sounds stay smooth; sharp attacks can sound doubled. enaga_stretch_player: one voice; the Sample must outlive
// its playing. The struct is about 2.4 KB.
class StretchPlayer {
public:
    // From the start of the sample, or frames [start, end), looping between them if loop; grain_s 0.02-0.1 (40 ms
    // suits most material, longer for pads, shorter for drums).
    void start(const Sample &sample, bool loop = false, float grain_s = 0.04f, float out_rate = 48000.0f) {
        start(sample, 0, 0, loop, grain_s, out_rate);
    }
    void start(const Sample &sample, uint32_t start, uint32_t end, bool loop, float grain_s = 0.04f,
               float out_rate = 48000.0f) {
        enaga_stretch_player_start(&state_, sample.state(), start, end, loop ? 1 : 0, grain_s, out_rate);
    }
    // start(sample, first, last) would take them as `loop` and `grain_s`: give `loop` too, start(sample, first,
    // last, false).
    template <class T> requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
    void start(const Sample &, T) = delete;
    template <class T, class U> requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
    void start(const Sample &, T, U) = delete;
    void stop() { state_.active = 0; }
    bool active() const { return state_.active != 0; }
    float position() const { return float(state_.position) * (1.0f / 4294967296.0f); }   // in frames

    // Writes n frames (a mono sample into left only): `speed` and `rate` as source frames an output frame, each
    // up to 8. sample.rate_for(0) for both plays it as recorded; speed x 0.5 takes twice as long at the same
    // pitch; rate_for(12) as the rate is an octave up at the same length. Speed 0 holds a moment still.
    int render(float *left, float *right, int n, float speed, float rate) {
        return enaga_stretch_player_render(&state_, left, right, n, speed, rate);
    }

    // For C functions on the same stretch player: enaga_stretch_player's fields are not part of the interface and may
    // change in any release.
    enaga_stretch_player *state() { return &state_; }
    const enaga_stretch_player *state() const { return &state_; }

private:
    enaga_stretch_player state_{};
};

class Resampler {
public:
    // A conversion from in_rate to out_rate (Hz), from the start of a sound; makes the table (16.6 KB).
    void init(uint32_t in_rate, uint32_t out_rate) {
        float *table = memory_.allocate(enaga_resample_table_size());
        enaga_resample_table(table, in_rate, out_rate);
        enaga_resampler_init(&state_, table, in_rate, out_rate);
        in_rate_ = in_rate;
        out_rate_ = out_rate;
    }
    // Another channel at the same rates, sharing other's table (other must outlive this one).
    void init(const Resampler &other) {
        enaga_resampler_init(&state_, other.state_.table, other.in_rate_, other.out_rate_);
        in_rate_ = other.in_rate_;
        out_rate_ = other.out_rate_;
    }
    // Back to the start of a sound, at the same rates.
    void reset() { enaga_resampler_init(&state_, state_.table, in_rate_, out_rate_); }
    // enaga_resample: returns the outputs written; used is set to the inputs taken.
    int process(const float *in, int n_in, float *out, int max_out, int &used) {
        return enaga_resample(&state_, in, n_in, out, max_out, &used);
    }

    // For C functions on the same resampler: enaga_resampler's fields are not part of the interface and may
    // change in any release.
    enaga_resampler *state() { return &state_; }
    const enaga_resampler *state() const { return &state_; }

private:
    enaga_resampler state_{};
    Memory memory_;
    uint32_t in_rate_ = 0, out_rate_ = 0;
};

}  // namespace enaga::dsp
