// Loader check app: starts a load and cancels it, then loads /SAMPLES/0.WAV to 9.WAV one after another with
// enaga::wav::Loader (7.WAV keeping its rate), logs each result and some frames for tests/test_sampler.py, then
// loads the parts of files in kRegions with load_region, then plays 0.WAV through a SamplePlayer.
// Log lines: "L<n> <result> <channels> <rate>", then "V<n> <frame> <channel> <value x 1e6>" for each frame asked;
// for region k, "R<k> <result> <channels> <rate>", "F<k> <file frames> 0 0" and "W<k> <frame> <channel> <value>".
#include <enaga/app.hpp>
#include <enaga/dsp.hpp>
#include <enaga/wav.hpp>

namespace {

constexpr int kFiles = 10;
constexpr uint32_t kFrames[] = {0, 1000, 5000};
constexpr uint32_t kRegionFrames[] = {0, 9, 500, 999, 1999};

struct Region { int file; uint32_t first, frames; bool int16; };
constexpr Region kRegions[] = {
    {1, 5000, 2000, false},     // within the first chunk read
    {1, 11000, 5000, false},    // past it (a seek), cut short by the file's end
    {1, 12000, 10, false},      // at the end: bad_region
    {0, 4410, 4410, false},     // converted from 44.1 kHz
    {6, 3000, 1000, true},      // after a long chunk, as int16
    {8, 11990, 100, false},     // a header saying 0 bytes
    {1, 0, 0, false},           // no frames: bad_region
};
constexpr int kRegionCount = int(sizeof kRegions / sizeof kRegions[0]);

void append(char *&out, const char *text) { while (*text) *out++ = *text++; }
void append(char *&out, int32_t value) {
    char digits[12];
    int n = 0;
    uint32_t magnitude = value < 0 ? uint32_t(-value) : uint32_t(value);
    do { digits[n++] = char('0' + magnitude % 10); magnitude /= 10; } while (magnitude);
    if (value < 0) *out++ = '-';
    while (n) *out++ = digits[--n];
}

}  // namespace

class Sampler : public enaga::App {
public:
    bool init() override {                                  // a load cancelled at once first: no callback
        loader_.load<&Sampler::loaded>("/SAMPLES/0.WAV", samples_[0], this);
        loader_.cancel();
        enaga::log(loader_.busy() ? "CANCEL BUSY" : "CANCEL IDLE");
        return true;
    }

    void update(uint32_t) override {
        if (cancelling_ && !loader_.busy()) {               // the file service has handed back the buffer
            cancelling_ = false;
            enaga::log("CANCELLED");
            next();
        }
        if (pause_ && !--pause_) next();
    }

    void audio(const float *, float *out, uint32_t frames) override {
        float left[ENAGA_BLOCK_FRAMES] = {}, right[ENAGA_BLOCK_FRAMES] = {};
        if (playing_) player_.render_add(left, right, int(frames), 1.0f, 1.0f, 1.0f);
        for (uint32_t i = 0; i < frames; i++) {
            out[2 * i] = left[i];
            out[2 * i + 1] = right[i];
        }
    }

private:
    void next() {
        while (index_ < kFiles) {
            char path[16] = "/SAMPLES/0.WAV";
            path[9] = char('0' + index_);
            int32_t r = loader_.load<&Sampler::loaded>(path, samples_[index_], this, index_ == 7 ? enaga::wav::Loader::keep_rate
                                                   : index_ == 6 ? enaga::wav::Loader::as_int16 : enaga::wav::Loader::Options(0));
            if (r >= 0) return;
            line("L", index_, r, 0, 0);                     // failed at once: no callback
            index_++;
        }
        if (!paused_) {                                     // a few frames for the test to read the log
            paused_ = true;
            pause_ = 10;
            return;
        }
        while (region_ < kRegionCount) {
            const Region &g = kRegions[region_];
            char path[16] = "/SAMPLES/0.WAV";
            path[9] = char('0' + g.file);
            int32_t r = loader_.load_region<&Sampler::region_loaded>(path, g.first, g.frames, part_, this,
                    g.int16 ? enaga::wav::Loader::as_int16 : enaga::wav::Loader::Options(0));
            if (r >= 0) return;
            line("R", region_, r, 0, 0);
            region_++;
        }
        if (playing_) return;
        player_.start(samples_[0]);
        player_.set_loop(enaga::dsp::SamplePlayer::forward, 0, samples_[0].frames());
        playing_ = true;
        enaga::log("PLAYING");
    }

    void loaded(int32_t result) {
        const enaga::dsp::Sample &s = samples_[index_];
        line("L", index_, result, int32_t(s.channels()), int32_t(s.rate()));
        line("T", index_, s.int16() ? 16 : 32, 0, 0);
        for (uint32_t frame : kFrames)
            for (uint32_t c = 0; c < s.channels(); c++)
                if (frame < s.frames()) {
                    uint32_t at = frame * s.channels() + c;
                    float v = (s.int16() ? float(s.data16()[at]) * (1.0f / 32768.0f) : s.data()[at]) * 1e6f;
                    line("V", index_, int32_t(frame), int32_t(c), int32_t(v < 0 ? v - 0.5f : v + 0.5f));
                }
        index_++;
        next();
    }

    void region_loaded(int32_t result) {
        line("R", region_, result, int32_t(part_.channels()), int32_t(part_.rate()));
        line("F", region_, int32_t(loader_.file_frames()), 0, 0);
        for (uint32_t frame : kRegionFrames)
            for (uint32_t c = 0; c < part_.channels(); c++)
                if (frame < part_.frames()) {
                    uint32_t at = frame * part_.channels() + c;
                    float v = (part_.int16() ? float(part_.data16()[at]) * (1.0f / 32768.0f) : part_.data()[at]) * 1e6f;
                    line("W", region_, int32_t(frame), int32_t(c), int32_t(v < 0 ? v - 0.5f : v + 0.5f));
                }
        region_++;
        pause_ = 10;
    }

    void line(const char *kind, int n, int32_t a, int32_t b, int32_t c) {
        char text[64], *out = text;
        append(out, kind);
        append(out, n);
        const int32_t values[] = {a, b, c};
        for (int32_t v : values) {
            *out++ = ' ';
            append(out, v);
        }
        *out = 0;
        enaga::log(text);
    }

    enaga::wav::Loader loader_;
    enaga::dsp::Sample samples_[kFiles], part_;
    enaga::dsp::SamplePlayer player_;
    volatile bool playing_ = false;
    bool cancelling_ = true;
    int index_ = 0, region_ = 0, pause_ = 0;
    bool paused_ = false;
};

ENAGA_APP(Sampler)
