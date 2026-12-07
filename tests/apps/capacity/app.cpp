// Capacity benchmark, B3 (docs/benchmark-plan.md): a workload the size of the stock SmplTrek engine's block, built
// from Enaga's DSP library, with each part timed. tools/capacity.py runs it on the emulator; on a unit it logs its
// figures over the debug port.
//
// The parts, in the order audio() runs them:
//   voices   tracks x voices SamplePlayers from int16 stereo samples in DDR, each at its own pitch, looping
//   eq       a peaking biquad on each channel of every track and of 5 more stereo channels (30 at 10 tracks)
//   insert   Chorus on track 0
//   mix      every track into the mix and the send bus, and its peak meter
//   send     Reverb on the send bus, into the mix
//   master   Compressor, then Limiter, on the mix
//   player   a 44.1 kHz int16 stereo "file" in memory, through two Resamplers, into the mix
//   record   the mix to int16, into a 1 MiB ring (the card's work is B4's, not timed here)
//
// Controls on a unit: knob A tracks (1-16), knob B voices a track (0-16), STEP 1-8 turn a part off and on. The
// emulator sets g_tracks, g_voices and g_parts directly. Every 256 blocks the mean cycles of each part and of the
// whole callback go to g_mean[] and g_total; update() logs them every 3 s in six lines starting "MIX ".
#include <enaga/app.hpp>
#include <enaga/dsp.h>
#include <enaga/dsp/dynamics.hpp>
#include <enaga/dsp/effects.hpp>
#include <enaga/dsp/filter.hpp>
#include <enaga/dsp/sample.hpp>

#include <cstdint>

namespace {

constexpr int N = ENAGA_BLOCK_FRAMES;
constexpr int kMaxTracks = 16, kMaxVoices = 16, kExtraChannels = 5;
constexpr int kParts = 8;
constexpr uint32_t kSampleFrames = 96000;      // 2 s at 48 kHz, int16 stereo: 384 KB a track
constexpr uint32_t kFileFrames = 441000;       // 10 s at 44.1 kHz
constexpr uint32_t kRingSamples = 1u << 19;    // int16: 1 MiB
constexpr uint32_t kWindow = 256;              // blocks averaged

const char *const kNames[kParts] = {"voices", "eq", "insert", "mix", "send", "master", "player", "record"};

inline uint32_t tscl() {
    uint32_t t;
    asm volatile("mvc .s2 TSCL, %0" : "=b"(t));
    return t;
}

void append(char *&out, const char *text) { while (*text) *out++ = *text++; }
void append(char *&out, uint32_t value) {
    char digits[12];
    int n = 0;
    do { digits[n++] = char('0' + value % 10); value /= 10; } while (value);
    while (n) *out++ = digits[--n];
}

}  // namespace

// Read and set by tools/capacity.py.
volatile uint32_t g_tracks = 4, g_voices = 4, g_parts = (1u << kParts) - 1;   // 4 x 4 fits with GCC alone too
volatile uint32_t g_mean[kParts], g_total, g_worst, g_windows;
volatile uint32_t g_ready;

class Capacity : public enaga::App {
public:
    bool init() override {
        uint32_t seed = 0x1234567u;
        for (int t = 0; t < kMaxTracks; t++) {
            if (!samples_[t].allocate(kSampleFrames, 2, 48000, true)) return false;
            int16_t *d = samples_[t].data16();
            uint32_t phase = 0, step = 0x01000000u + uint32_t(t) * 0x00400000u;
            for (uint32_t i = 0; i < 2 * kSampleFrames; i += 2) {   // a saw with some noise: no zeros to skip
                phase += step;
                int32_t v = int32_t(phase >> 18) - 8192 + int32_t(enaga_xorshift(&seed) >> 21) - 1024;
                d[i] = int16_t(v);
                d[i + 1] = int16_t(-v);
            }
            for (int v = 0; v < kMaxVoices; v++) {
                enaga::dsp::SamplePlayer &p = players_[t][v];
                p.start(samples_[t], uint32_t(v) * 4801u % kSampleFrames, 0);
                p.set_loop(enaga::dsp::SamplePlayer::forward, 0, kSampleFrames);
                rates_[t][v] = samples_[t].rate_for(float((v * 5 + t) % 15 - 7) + 0.1f);
            }
        }
        for (int c = 0; c < 2 * (kMaxTracks + kExtraChannels); c++)
            eq_c_[c] = enaga::dsp::BiquadCoefficients::make(enaga::dsp::BiquadCoefficients::peak,
                                                            200.0f + 150.0f * float(c), 0.9f, 48000.0f, 3.0f);
        chorus_.init(48000.0f);
        chorus_.set(0.7f, 0.6f);
        reverb_.init(48000.0f);
        reverb_.set(2.5f, 0.4f);
        compressor_.set(-18.0f, 4.0f, 0.005f, 0.1f);
        limiter_.init(0.002f, 48000.0f);
        limiter_.set(-0.3f, 0.1f);
        file_ = new int16_t[2 * kFileFrames];
        for (uint32_t i = 0; i < 2 * kFileFrames; i++) file_[i] = int16_t(enaga_xorshift(&seed) >> 18);
        resample_l_.init(44100, 48000);
        resample_r_.init(resample_l_);
        ring_ = new int16_t[kRingSamples];
        enaga::log("capacity ready");
        g_ready = 1;
        return true;
    }

    void update(uint32_t now) override {
        if (int32_t(now - logged_) < 3000) return;
        logged_ = now;
        char text[48], *out = text;                        // the log keeps 39 characters a line
        append(out, "MIX T"); append(out, uint32_t(g_tracks)); append(out, " V"); append(out, uint32_t(g_voices));
        append(out, " LOAD "); append(out, enaga::audio_load_average()); append(out, " ");
        append(out, enaga::audio_load_max(true)); append(out, " OVR "); append(out, enaga::audio_overruns());
        *out = 0;
        enaga::log(text);
        out = text;
        append(out, "MIX TOTAL "); append(out, uint32_t(g_total)); append(out, " WORST "); append(out, uint32_t(g_worst));
        *out = 0;
        enaga::log(text);
        for (int p = 0; p < kParts; p += 2) {
            out = text;
            append(out, "MIX "); append(out, kNames[p]); append(out, " "); append(out, uint32_t(g_mean[p]));
            append(out, " "); append(out, kNames[p + 1]); append(out, " "); append(out, uint32_t(g_mean[p + 1]));
            *out = 0;
            enaga::log(text);
        }
    }

    void on_encoder(int encoder, int delta) override {
        if (encoder == 0) g_tracks = clamp(int(g_tracks) + delta, 1, kMaxTracks);
        if (encoder == 1) g_voices = clamp(int(g_voices) + delta, 0, kMaxVoices);
    }

    void on_key(int key, bool down) override {
        if (down && key >= ENAGA_KEY_STEP1 && key < ENAGA_KEY_STEP1 + kParts) g_parts = g_parts ^ (1u << (key - ENAGA_KEY_STEP1));
    }

    void audio(const float *in, float *out, uint32_t) override {
        const int tracks = int(g_tracks), voices = int(g_voices);
        const uint32_t parts = g_parts;
        uint32_t t[kParts + 1];
        const uint32_t start = tscl();

        // voices
        for (int k = 0; k < tracks; k++) {
            enaga_clear(track_l_[k], N);
            enaga_clear(track_r_[k], N);
            if (parts & 1)
                for (int v = 0; v < voices; v++)
                    players_[k][v].render_add(track_l_[k], track_r_[k], N, rates_[k][v], 0.1f, 0.1f);
        }
        t[0] = tscl();

        // eq: the tracks', then 5 more stereo channels fed from the input
        if (parts & 2) {
            for (int k = 0; k < tracks; k++) {
                eq_[2 * k].process(track_l_[k], track_l_[k], N, eq_c_[2 * k]);
                eq_[2 * k + 1].process(track_r_[k], track_r_[k], N, eq_c_[2 * k + 1]);
            }
            for (int i = 0; i < N; i++) { in_l_[i] = in[2 * i]; in_r_[i] = in[2 * i + 1]; }
            for (int c = 0; c < kExtraChannels; c++) {
                int e = 2 * (kMaxTracks + c);
                eq_[e].process(in_l_, extra_l_, N, eq_c_[e]);
                eq_[e + 1].process(in_r_, extra_r_, N, eq_c_[e + 1]);
            }
        }
        t[1] = tscl();

        // insert
        if (parts & 4) chorus_.process(track_l_[0], track_r_[0], track_l_[0], track_r_[0], N, 0.5f);
        t[2] = tscl();

        // mix and meters
        enaga_clear(main_l_, N); enaga_clear(main_r_, N);
        enaga_clear(send_l_, N); enaga_clear(send_r_, N);
        if (parts & 8)
            for (int k = 0; k < tracks; k++) {
                enaga_mix(main_l_, track_l_[k], N, 0.5f);
                enaga_mix(main_r_, track_r_[k], N, 0.5f);
                enaga_mix(send_l_, track_l_[k], N, 0.2f);
                enaga_mix(send_r_, track_r_[k], N, 0.2f);
                float peak = 0.0f;
                for (int i = 0; i < N; i++) {
                    float a = track_l_[k][i] < 0 ? -track_l_[k][i] : track_l_[k][i];
                    float b = track_r_[k][i] < 0 ? -track_r_[k][i] : track_r_[k][i];
                    if (a > peak) peak = a;
                    if (b > peak) peak = b;
                }
                peaks_[k] = peak;
            }
        t[3] = tscl();

        // send
        if (parts & 16) reverb_.process(send_l_, send_r_, main_l_, main_r_, N, 0.3f);
        t[4] = tscl();

        // master
        if (parts & 32) {
            compressor_.process(main_l_, main_r_, N);
            limiter_.process(main_l_, main_r_, N);
        }
        t[5] = tscl();

        // player
        if (parts & 64) {
            int got = 0;
            while (got < N) {
                if (pending_ == 0) {
                    if (file_at_ + 32 > kFileFrames) file_at_ = 0;
                    enaga_pcm_to_float(file_ + 2 * file_at_, ENAGA_PCM_S16, 2, file_l_, 32);
                    enaga_pcm_to_float(file_ + 2 * file_at_ + 1, ENAGA_PCM_S16, 2, file_r_, 32);
                    file_at_ += 32;
                    pending_ = 32;
                    offset_ = 0;
                }
                int used = 0, used_r = 0;
                int made = resample_l_.process(file_l_ + offset_, pending_, player_l_ + got, N - got, used);
                resample_r_.process(file_r_ + offset_, pending_, player_r_ + got, N - got, used_r);
                offset_ += used;
                pending_ -= used;
                got += made;
            }
            enaga_mix(main_l_, player_l_, N, 0.3f);
            enaga_mix(main_r_, player_r_, N, 0.3f);
        }
        t[6] = tscl();

        for (int i = 0; i < N; i++) { out[2 * i] = main_l_[i]; out[2 * i + 1] = main_r_[i]; }

        // record
        if (parts & 128) {
            enaga_float_to_int16(out, ring_ + ring_at_, 2 * N);
            ring_at_ = (ring_at_ + 2 * N) & (kRingSamples - 1);
        }
        t[7] = tscl();

        uint32_t last = start;
        for (int p = 0; p < kParts; p++) { sums_[p] += t[p] - last; last = t[p]; }
        uint32_t total = t[7] - start;
        total_sum_ += total;
        if (total > worst_) worst_ = total;
        if (++blocks_ == kWindow) {
            for (int p = 0; p < kParts; p++) { g_mean[p] = sums_[p] / kWindow; sums_[p] = 0; }
            g_total = total_sum_ / kWindow;
            g_worst = worst_;
            g_windows = g_windows + 1;
            total_sum_ = worst_ = blocks_ = 0;
        }
    }

private:
    static uint32_t clamp(int v, int lo, int hi) { return uint32_t(v < lo ? lo : v > hi ? hi : v); }

    enaga::dsp::Sample samples_[kMaxTracks];
    enaga::dsp::SamplePlayer players_[kMaxTracks][kMaxVoices];
    float rates_[kMaxTracks][kMaxVoices];
    enaga::dsp::Biquad eq_[2 * (kMaxTracks + kExtraChannels)];
    enaga::dsp::BiquadCoefficients eq_c_[2 * (kMaxTracks + kExtraChannels)];
    enaga::dsp::Chorus chorus_;
    enaga::dsp::Reverb reverb_;
    enaga::dsp::Compressor compressor_;
    enaga::dsp::Limiter limiter_;
    enaga::dsp::Resampler resample_l_, resample_r_;
    int16_t *file_ = nullptr, *ring_ = nullptr;
    uint32_t file_at_ = 0, ring_at_ = 0;
    int pending_ = 0, offset_ = 0;
    float track_l_[kMaxTracks][N], track_r_[kMaxTracks][N];
    float in_l_[N], in_r_[N], extra_l_[N], extra_r_[N];
    float main_l_[N], main_r_[N], send_l_[N], send_r_[N];
    float file_l_[32], file_r_[32], player_l_[N], player_r_[N];
    float peaks_[kMaxTracks];
    uint32_t sums_[kParts] = {}, total_sum_ = 0, worst_ = 0, blocks_ = 0;
    uint32_t logged_ = 0;
};

ENAGA_APP(Capacity)
