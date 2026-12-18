// An app dropped while the card's own context runs (tests/test_card_context.py): sixteen streams play
// /SAMPLES/LONG.RAW through 16 KiB rings, read four times faster than real time so the card's rounds are always busy, and HANG.TXT in the app's folder says
// after how many milliseconds of playing audio() hangs, so the watchdog drops the app (APP HUNG IN AUDIO) on
// whatever stack the audio interrupt came on.
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

namespace files = enaga::files;

class CardHang : public enaga::App {
public:
    bool init() override {
        char text[16] = {};
        char path[64] = {};
        const char *folder = files::data_folder();
        int n = 0;
        for (const char *p = folder; *p; p++) path[n++] = *p;
        for (const char *p = "/HANG.TXT"; *p; p++) path[n++] = *p;
        if (files::read_all(path, text, sizeof text - 1) > 0) {
            after_ = 0;
            for (const char *p = text; *p >= '0' && *p <= '9'; p++) after_ = after_ * 10 + uint32_t(*p - '0');
        }
        for (int i = 0; i < kStreams; i++) {
            rings_[i] = new uint8_t[kRing];
            if (streams_[i].open("/SAMPLES/LONG.RAW", uint32_t(i) * 131072u, rings_[i], kRing) != ENAGA_FILE_OK) return false;
        }
        return true;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        uint8_t block[64 * 16];
        if (hang_) for (;;) {}
        if (playing_) for (int i = 0; i < kStreams; i++) streams_[i].read(block, frames * 16);
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
    }

    void update(uint32_t ms) override {
        if (!playing_) {
            for (int i = 0; i < kStreams; i++) if (!streams_[i].ready()) return;
            playing_ = true;
            started_ = ms;
            enaga::log("CARDHANG PLAYING");
        } else if (!hang_ && ms - started_ >= after_) {
            hang_ = true;
        }
    }

private:
    static constexpr int kStreams = 16;
    static constexpr uint32_t kRing = 16384;
    files::Stream streams_[kStreams];
    uint8_t *rings_[kStreams] = {};
    volatile bool playing_ = false, hang_ = false;
    uint32_t started_ = 0, after_ = 200;
};

ENAGA_APP(CardHang)
