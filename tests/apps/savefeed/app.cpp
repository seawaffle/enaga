// Streams fed during an immediate call (tests/test_card_context.py): a stream plays /SAMPLES/LONG.RAW through a
// 4 KiB ring (21 ms of 16-bit stereo), read in audio() as a player would; once it runs, update() makes one
// files::save of 2 MiB, which holds the main loop meanwhile. Logs "SAVEFEED <underruns during the save> <ms>".
// Enaga tops up the stream between the save's pieces, so none should come.
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

namespace files = enaga::files;

class SaveFeed : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRing];
        data_ = new uint8_t[kSave];
        for (uint32_t i = 0; i < kSave; i++) data_[i] = uint8_t(i * 13);
        return stream_.open("/SAMPLES/LONG.RAW", 0, ring_, kRing) == ENAGA_FILE_OK;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        uint8_t block[64 * 4];
        if (playing_) stream_.read(block, frames * 4);
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
    }

    void update(uint32_t ms) override {
        if (done_ || !stream_.ready()) return;
        if (!playing_) { playing_ = true; started_ = ms; return; }
        if (ms - started_ < 100) return;                         // the stream settled first
        const uint32_t before = stream_.status().underruns, start = enaga::ms();
        const int32_t saved = files::save("/ENAGA/DATA/SAVEFEED/BIG.BIN", data_, kSave);
        const uint32_t took = enaga::ms() - start, during = stream_.status().underruns - before;
        char line[40] = "SAVEFEED ";
        int n = 9;
        n = put(line, n, saved == ENAGA_FILE_OK ? during : 999999);
        line[n++] = ' ';
        n = put(line, n, took);
        line[n] = 0;
        enaga::log(line);
        done_ = true;
    }

private:
    static int put(char *line, int n, uint32_t v) {
        char digits[12];
        int k = 0;
        do { digits[k++] = char('0' + v % 10); v /= 10; } while (v);
        while (k) line[n++] = digits[--k];
        return n;
    }

    static constexpr uint32_t kRing = 4096, kSave = 2u << 20;
    files::Stream stream_;
    uint8_t *ring_ = nullptr, *data_ = nullptr;
    volatile bool playing_ = false;
    bool done_ = false;
    uint32_t started_ = 0;
};

ENAGA_APP(SaveFeed)
