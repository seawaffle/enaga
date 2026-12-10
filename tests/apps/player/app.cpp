// wav::StreamPlayer test app (tests/test_stream_player.py). The card holds /SAMPLES/A24.WAV (24-bit stereo at
// 48 kHz, 72,000 frames; sample j is (j * 7919 + (j >> 11) * 13) mod 2^24, as signed 24-bit) and /SAMPLES/B.WAV
// (16-bit stereo at 44.1 kHz, 66,150 frames). The app plays A24 at its own rate through a 16 KiB ring, checking
// every sample in audio() (its 6-byte frames split across the ring's reads), and B seven times at once converted
// to 48 kHz, timing their render_add calls. Then it seeks A24 to frame 1000 and checks a block, writes one line
// per check, "<check> <result>", to RESULTS.TXT in its folder and logs "PLAYER DONE".
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

namespace {
namespace files = enaga::files;
namespace wav = enaga::wav;

constexpr int kB = 7;
constexpr uint32_t kRingA = 1u << 14, kRingB = 1u << 16;

inline uint32_t tscl() {
    uint32_t t;
    asm volatile("mvc .s2 TSCL, %0" : "=b"(t));
    return t;
}
// Sample j of A24 as the player should give it: the same 3 bytes through the same conversion.
float expected(uint32_t j) {
    uint32_t v = (j * 7919u + (j >> 11) * 13u) & 0xFFFFFFu;
    uint8_t b[3] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)};
    float f;
    enaga_pcm_to_float(b, enaga_pcm_format(wav::pcm, 24), 1, &f, 1);
    return f;
}
}  // namespace

class Player : public enaga::App {
public:
    bool init() override {
        ring_a_ = new uint8_t[kRingA];
        for (auto &r : rings_b_) r = new uint8_t[kRingB];
        return rings_b_[kB - 1] != nullptr;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        if (!playing_) return;
        float l[64], r[64];
        int made = a_.render(l, r, int(frames), 1.0f);
        for (int i = 0; i < made; i++, a_frames_++)
            if (l[i] != expected(2 * a_frames_) || r[i] != expected(2 * a_frames_ + 1)) a_mismatches_++;
        for (int i = 0; i < 64; i++) l[i] = r[i] = 0.0f;
        uint32_t start = tscl();
        for (auto &b : b_) b_made_ += uint32_t(b.render_add(l, r, int(frames), b.rate_for(0.0f), 0.5f, 0.5f));
        uint32_t took = tscl() - start;
        if (!b_[0].finished()) {
            b_cycles_ += took;
            b_blocks_++;
            if (took > b_max_) b_max_ = took;
        }
        if (a_.finished() && b_[kB - 1].finished()) playing_ = false;
    }

    void update(uint32_t) override {
        switch (phase_) {
        case 0:
            check("open_a", a_.open("/SAMPLES/A24.WAV", ring_a_, kRingA));
            for (int k = 0; k < kB; k++) check("open_b", b_[k].open("/SAMPLES/B.WAV", rings_b_[k], kRingB));
            phase_ = 1;
            break;
        case 1: {
            bool all = a_.ready();
            for (auto &b : b_) all = b.ready() && all;
            if (all) { playing_ = true; phase_ = 2; }
            if (a_.state() < 0) { check("a_failed", a_.state()); phase_ = 4; }
            break;
        }
        case 2:
            if (!playing_) {
                check("a_state", a_.state());
                check("a_frames", int32_t(a_frames_));
                check("a_position", int32_t(a_.position()));
                check("a_mismatches", a_mismatches_);
                check("a_underruns", int32_t(a_.underruns()));
                int32_t underruns = 0;
                for (auto &b : b_) underruns += int32_t(b.underruns());
                check("b_underruns", underruns);
                check("b_made", int32_t(b_made_));
                check("b_cycles_average", int32_t(b_cycles_ / (b_blocks_ ? b_blocks_ : 1)));
                check("b_cycles_max", int32_t(b_max_));
                check("seek", a_.seek(1000));
                phase_ = 3;
            }
            break;
        case 3:
            if (a_.ready()) {
                float l[64], r[64];
                int made = a_.render(l, r, 64, 1.0f);          // main context here: audio() no longer renders it
                int32_t bad = 0;
                for (int i = 0; i < made; i++)
                    if (l[i] != expected(2 * (1000 + i)) || r[i] != expected(2 * (1000 + i) + 1)) bad++;
                check("seek_made", made);
                check("seek_mismatches", bad);
                phase_ = 4;
            }
            break;
        case 4: {
            a_.close();
            for (auto &b : b_) b.close();
            char path[64];
            join(path, files::data_folder(), "/RESULTS.TXT");
            enaga::log(files::save(path, results_, used_) == ENAGA_FILE_OK ? "PLAYER DONE" : "PLAYER SAVE FAILED");
            phase_ = 99;
            break;
        }
        default: break;
        }
    }

private:
    void check(const char *name, int32_t value) {
        uint32_t i = 0;
        while (name[i] && used_ < sizeof results_ - 16) results_[used_++] = name[i++];
        results_[used_++] = ' ';
        char digits[12];
        int n = 0;
        uint32_t v = value < 0 ? uint32_t(-value) : uint32_t(value);
        do digits[n++] = char('0' + v % 10); while (v /= 10);
        if (value < 0) results_[used_++] = '-';
        while (n) results_[used_++] = digits[--n];
        results_[used_++] = '\n';
    }
    static void join(char *out, const char *a, const char *b) {
        while (*a) *out++ = *a++;
        while (*b) *out++ = *b++;
        *out = 0;
    }

    uint8_t *ring_a_ = nullptr, *rings_b_[kB] = {};
    wav::StreamPlayer a_, b_[kB];
    volatile bool playing_ = false;
    uint32_t a_frames_ = 0, b_made_ = 0, b_cycles_ = 0, b_blocks_ = 0, b_max_ = 0;   // audio()'s, read once it stops
    int32_t a_mismatches_ = 0;
    int phase_ = 0;
    char results_[1024] = {};
    uint32_t used_ = 0;
};

ENAGA_APP(Player)
