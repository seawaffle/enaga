// wav::StreamPlayer loop regions on the emulator (tests/test_stream_player.py): /SAMPLES/A24.WAV as the player app's
// (24-bit stereo, 72,000 frames, every sample known). It plays from frame 0 with a loop of 20,000-30,000 through two
// 16 KiB rings, checking every sample in audio() against the frame it should be (into the loop, then round it); in
// the third time round, at the loop's middle, update() moves it to 40,000-52,000, played on into and round in turn.
// At the end of the fifth lap in all, logs "LOOP <mismatches> <underruns> <laps> <frames>", then "LOOP DONE".
#include <enaga/app.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

namespace {
namespace wav = enaga::wav;
constexpr uint32_t kRing = 1u << 14;

float expected(uint32_t j) {                             // tests/apps/player's
    uint32_t v = (j * 7919u + (j >> 11) * 13u) & 0xFFFFFFu;
    uint8_t b[3] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)};
    float f;
    enaga_pcm_to_float(b, enaga_pcm_format(wav::pcm, 24), 1, &f, 1);
    return f;
}
}  // namespace

class Looper : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRing];
        ring2_ = new uint8_t[kRing];
        return player_.open("/SAMPLES/A24.WAV", ring_, kRing) == ENAGA_FILE_OK;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        if (!playing_) return;
        float l[64], r[64];
        const uint32_t under = player_.underruns();
        int made = player_.render(l, r, int(frames), 1.0f);
        if (player_.underruns() != under) underruns_++;
        const uint32_t start = player_.loop_start(), end = player_.loop_end();   // as taken up for this block
        for (int i = 0; i < made; i++) {
            if (l[i] != expected(2 * next_) || r[i] != expected(2 * next_ + 1)) mismatches_++;
            frames_++;
            if (++next_ == end) { next_ = start; laps_++; }
        }
        if (moved_ ? laps_ >= 5 : laps_ >= 2 && next_ > 24000 && next_ < 26000) playing_ = false;
    }

    void update(uint32_t) override {
        if (step_ == 0 && player_.state() == wav::StreamPlayer::filling) {   // the header read: the loop, then play
            if (player_.loop(20000, 30000, ring2_, kRing) != ENAGA_FILE_OK) { enaga::log("LOOP FAILED"); step_ = 9; return; }
            step_ = 1;
        }
        if (step_ == 1 && player_.ready()) { playing_ = true; step_ = 2; }
        if (step_ == 2 && !playing_) {                   // in the middle of the third time round: moved
            player_.loop(40000, 52000, nullptr, 0);
            moved_ = true;
            playing_ = true;
            step_ = 3;
        }
        if (step_ == 3 && !playing_) {
            char text[40] = "LOOP ";
            int k = 5;
            const uint32_t values[] = {mismatches_, underruns_, laps_, frames_};
            for (uint32_t v : values) { k = put(text, k, v); text[k++] = ' '; }
            text[k - 1] = 0;
            enaga::log(text);
            enaga::log("LOOP DONE");
            step_ = 4;
        }
    }

private:
    static int put(char *text, int k, uint32_t v) {
        char d[12];
        int n = 0;
        do { d[n++] = char('0' + v % 10); v /= 10; } while (v);
        while (n) text[k++] = d[--n];
        return k;
    }
    wav::StreamPlayer player_;
    uint8_t *ring_ = nullptr, *ring2_ = nullptr;
    volatile bool playing_ = false, moved_ = false;
    uint32_t mismatches_ = 0, underruns_ = 0, laps_ = 0, frames_ = 0, next_ = 0;   // audio's; read once it stops
    int step_ = 0;
};

ENAGA_APP(Looper)
