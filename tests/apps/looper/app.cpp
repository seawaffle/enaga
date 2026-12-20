// wav::StreamPlayer loop regions on the emulator (tests/test_stream_player.py): /SAMPLES/A24.WAV as the player app's
// (24-bit stereo, 72,000 frames, every sample known). It plays from frame 0 with a loop of 20,000-30,000 through two
// 16 KiB rings, checking every sample in audio() against the frame it should be (into the loop, then round it); in
// the third time round, at the loop's middle, update() moves it to 40,000-52,000, played on into and round in turn.
// At the end of the fifth lap in all, logs "LOOP <mismatches> <underruns> <laps> <frames>", then "LOOP DONE".
// Then short loops from frame 10,000, of 4,800, 2,400, 1,200 and 512 frames (100 ms down to loop_min), 20 laps each:
// "LOOP SHORT <frames> <mismatches> <underruns>" for each, then "LOOP SHORT DONE". A loop shorter than a ring's refill
// after the join underruns; on the emulator, whose card answers at once, none does (tests/unit/loop.py on a unit).
// With no /SAMPLES/A24.WAV (on a unit) it first saves the same file in its own folder (432,044 bytes) and plays that.
#include <enaga/app.hpp>
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

namespace {
namespace wav = enaga::wav;
namespace files = enaga::files;
constexpr uint32_t kRing = 1u << 14, kFrames = 72000, kShortStart = 10000, kShortLaps = 20;
constexpr uint32_t kShort[] = {4800, 2400, 1200, wav::StreamPlayer::loop_min};
constexpr int kShorts = int(sizeof kShort / sizeof kShort[0]);

uint32_t value(uint32_t j) { return (j * 7919u + (j >> 11) * 13u) & 0xFFFFFFu; }   // sample j, interleaved

float expected(uint32_t j) {                             // tests/apps/player's
    uint32_t v = value(j);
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
        const char *path = "/SAMPLES/A24.WAV";
        files::Info info{};
        if (files::info(path, info) != ENAGA_FILE_OK) {      // on a unit: the same file, made here
            static char own[64];
            int n = 0;
            for (const char *p = files::data_folder(); *p; p++) own[n++] = *p;
            for (const char *p = "/A24.WAV"; *p; p++) own[n++] = *p;
            own[n] = 0;
            path = own;
            wav::Format f;
            f.bits = 24;
            const uint32_t bytes = kFrames * f.frame_bytes();
            uint8_t *file = new uint8_t[44 + bytes];
            wav::header(file, f, bytes);
            for (uint32_t j = 0; j < 2 * kFrames; j++) {
                const uint32_t v = value(j);
                file[44 + 3 * j] = uint8_t(v);
                file[45 + 3 * j] = uint8_t(v >> 8);
                file[46 + 3 * j] = uint8_t(v >> 16);
            }
            const int32_t r = files::save(path, file, 44 + bytes);
            delete[] file;
            if (r != ENAGA_FILE_OK) { enaga::log("LOOP SAVE FAILED"); return false; }
        }
        return player_.open(path, ring_, kRing) == ENAGA_FILE_OK;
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
        if (short_ ? laps_ >= kShortLaps : moved_ ? laps_ >= 5 : laps_ >= 2 && next_ > 24000 && next_ < 26000)
            playing_ = false;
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
        if (step_ == 4 || (step_ == 6 && !playing_)) {      // the next short loop: stopped, moved, sent to its start
            if (step_ == 6) {
                char text[40] = "LOOP SHORT ";
                int k = 11;
                const uint32_t values[] = {kShort[short_n_], mismatches_, underruns_};
                for (uint32_t v : values) { k = put(text, k, v); text[k++] = ' '; }
                text[k - 1] = 0;
                enaga::log(text);
                short_n_++;
            }
            if (short_n_ == kShorts) { enaga::log("LOOP SHORT DONE"); step_ = 7; return; }
            if (player_.loop(kShortStart, kShortStart + kShort[short_n_], nullptr, 0) != ENAGA_FILE_OK) {
                enaga::log("LOOP SHORT FAILED");
                step_ = 7;
                return;
            }
            player_.seek(kShortStart);
            mismatches_ = underruns_ = laps_ = 0;
            next_ = kShortStart;
            short_ = true;
            step_ = 5;
        }
        if (step_ == 5 && player_.ready()) { playing_ = true; step_ = 6; }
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
    volatile bool playing_ = false, moved_ = false, short_ = false;
    uint32_t mismatches_ = 0, underruns_ = 0, laps_ = 0, frames_ = 0, next_ = 0;   // audio's; read once it stops
    int step_ = 0, short_n_ = 0;
};

ENAGA_APP(Looper)
