// Stream seeks (tests/test_stream_seek.py): /SAMPLES/PAT.RAW holds at each 4-byte word its own byte offset, so the
// first word read tells where a stream is. One stream (16 KiB ring) opened at an offset, then moved with seek():
// far ahead, twice in a row, past the end, back from the end; then a seek on a recording. Logs "SEEK MARK" when the
// seeks begin and "SEEK DONE" after the last, then writes RESULTS.TXT in its folder, one "<check> <value>" a line.
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

namespace files = enaga::files;

class Seek : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRing];
        result("open", stream_.open("/SAMPLES/PAT.RAW", 1000, ring_, kRing));
        return true;
    }

    void update(uint32_t ms) override {
        switch (step_) {
        case 0:                                              // opened at 1000
            // After Enaga's boot record has marked the app running (2 s in, a write to the card's FAT): from the
            // mark, any FAT sector read is the seeks'.
            if (!started_) started_ = ms ? ms : 1;
            if (!stream_.ready() || ms - started_ < 2500) return;
            result("open_at", first());
            enaga::log("SEEK MARK");
            seek("far", 3u << 20);
            // At once: the ring's old bytes are gone, the stream fills again, and a read neither gives nor counts.
            {
                uint8_t b[16];
                const uint32_t before = stream_.status().underruns;
                result("far_state", stream_.status().state);
                result("far_read_now", int32_t(stream_.read(b, sizeof b)));
                result("far_underruns", int32_t(stream_.status().underruns - before));
            }
            break;
        case 1:
            if (!stream_.ready()) return;
            result("far_at", first());
            seek("first", 100);
            seek("second", 2u << 20);                        // before the first was served: the second counts
            break;
        case 2:
            if (!stream_.ready()) return;
            result("twice_at", first());
            seek("past", 64u << 20);                         // past the end: ended
            break;
        case 3: {
            const int32_t state = stream_.status().state;
            if (state == ENAGA_STREAM_FILLING) return;
            result("past_state", state);
            seek("back", 4);
            break;
        }
        case 4:
            if (!stream_.ready()) return;
            result("back_at", first());
            enaga::log("SEEK DONE");                         // the seeks' end; what follows makes files, 100 ms on
            done_ = ms;
            step_++;
            break;
        case 5:
            if (ms - done_ < 100) return;
            {
                files::Stream recording;
                uint8_t *ring = new uint8_t[4096];
                result("create", recording.create("/RECORD/SEEK.RAW", 0, ring, 4096));
                result("seek_recording", recording.seek(0));
                recording.close();
            }
            result("seek_closed", files::Stream().seek(0));
            step_++;
            break;
        case 6:
            files::save("/ENAGA/DATA/SEEK/RESULTS.TXT", text_, length_);
            enaga::log("SEEK SAVED");
            step_++;
            break;
        default:
            break;
        }
    }

private:
    void seek(const char *name, uint32_t offset) {
        char key[24];
        int n = 0;
        for (const char *p = name; *p; p++) key[n++] = *p;
        for (const char *p = "_seek"; *p; p++) key[n++] = *p;
        key[n] = 0;
        result(key, stream_.seek(offset));
        if (name[0] != 'f' || name[1] != 'i') step_++;      // "first" is followed by "second" in the same step
    }

    int32_t first() {                                       // the word at the stream's position: its offset
        uint8_t b[4];
        if (stream_.read(b, 4) != 4) return -1;
        return int32_t(b[0] | b[1] << 8 | b[2] << 16 | uint32_t(b[3]) << 24);
    }

    void result(const char *name, int32_t value) {
        for (const char *p = name; *p && length_ < sizeof text_ - 16; p++) text_[length_++] = *p;
        text_[length_++] = ' ';
        if (value < 0) { text_[length_++] = '-'; value = -value; }
        char digits[12];
        int k = 0;
        do { digits[k++] = char('0' + value % 10); value /= 10; } while (value);
        while (k) text_[length_++] = digits[--k];
        text_[length_++] = '\n';
    }

    static constexpr uint32_t kRing = 16384;
    files::Stream stream_;
    uint8_t *ring_ = nullptr;
    int step_ = 0;
    uint32_t started_ = 0, done_ = 0;
    char text_[1024];
    uint32_t length_ = 0;
};

ENAGA_APP(Seek)
