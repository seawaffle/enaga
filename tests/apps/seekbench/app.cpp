// Benchmark B12 (docs/benchmark-plan.md): seeks and a large save beside playing streams, on a unit. First it writes
// nine files of 6,144,000 bytes, F00.WAV to F08.WAV, in its own folder (data_folder(), /ENAGA/DATA/TRY/SEEKBENCH when
// sent from RAM), 64 KiB at a time; files already there at that size are kept. "B12 start" before, "B12 ready" after.
// Lines start "B12 ", the log keeping 39 characters a line; "B12 done" at the end.
//   1. "B12 SEEK <n> RDY <total ms> <max ms> GAP <ms>": n seeks of one stream (64 KiB ring, F00) to scattered offsets,
//      each from Stream::seek to ready(); GAP the longest time between two update() calls meanwhile.
//   2. "B12 OPEN <total ms> <max ms>", then "B12 REOPEN <n> RDY <total> <max> GAP <ms>": the same moves the old way,
//      closing the stream and opening it at the offset: OPEN the time inside open() (which holds the main loop), RDY
//      to ready(). (Times are totals over the n moves, then the longest.)
//   3. "B12 BUSY <n> RDY <total> <max> UND <underruns> GAP <ms>": as 1 while eight more streams play F01-F08 (64 KiB
//      rings, read in audio() at 16-bit stereo's rate): their underruns over the seeks.
//   4. "B12 SAVE <ms> UND <underruns> GAP <ms>": a 4 MiB files::save into the app's folder while the eight play (an
//      immediate call: GAP is the save itself); their underruns meanwhile. The file is removed after.
// Then "B12 CARD_PAUSES" is in STATUS for the script to read.
#include <enaga/app.hpp>
#include <enaga/files.hpp>

#include <cstdint>

namespace files = enaga::files;

namespace {
constexpr int kSeeks = 40, kPlay = 8;
constexpr uint32_t kRing = 65536, kFile = 6144000, kSave = 4u << 20;
constexpr uint32_t kChunk = 65536;
}  // namespace

class SeekBench : public enaga::App {
public:
    bool init() override {
        ring_ = new uint8_t[kRing];
        for (int i = 0; i < kPlay; i++) rings_[i] = new uint8_t[kRing];
        chunk_ = new uint8_t[kChunk];
        for (uint32_t i = 0; i < kChunk; i++) chunk_[i] = uint8_t(i * 13);
        enaga::log("B12 start");
        return true;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        uint8_t block[64 * 4];
        if (playing_) for (int i = 0; i < kPlay; i++) others_[i].read(block, frames * 4);
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
    }

    void update(uint32_t ms) override {
        if (last_ && ms - last_ > gap_) gap_ = ms - last_;
        last_ = ms;
        if (done_) return;
        if (prep_ <= kPlay + 1) { prepare(); return; }
        switch (phase_) {
        case 0: start(ms, false); break;                     // open F00 at 0
        case 1: if (seeking(ms)) return; line("SEEK"); start(ms, true); break;
        case 2: if (seeking(ms)) return; line("REOPEN"); play(); break;
        case 3:                                              // the eight ready, then the seeks among them
            for (int i = 0; i < kPlay; i++) if (!others_[i].ready()) return;
            playing_ = true;
            under_ = underruns();
            start(ms, false);
            break;
        case 4: if (seeking(ms)) return; line("BUSY"); save(); break;
        default: break;
        }
    }

private:
    void prepare() {                                         // F00 to F08, one 64 KiB write at a time
        if (writing_) return;
        if (!file_.is_open()) {
            if (prep_ == kPlay + 1) { prep_++; enaga::log("B12 ready"); return; }
            files::Info info{};
            if (files::info(path(prep_), info) == ENAGA_FILE_OK && info.size == kFile) { prep_++; return; }
            if (file_.open(path(prep_), ENAGA_FILE_WRITE) != ENAGA_FILE_OK) { enaga::log("B12 PREP FAILED"); done_ = true; return; }
            written_ = 0;
        }
        if (written_ >= kFile) { file_.close(); prep_++; return; }
        piece_ = kFile - written_ < kChunk ? kFile - written_ : kChunk;
        writing_ = true;
        if (file_.write<&SeekBench::wrote>(chunk_, piece_, this) != ENAGA_FILE_OK) { enaga::log("B12 PREP FAILED"); done_ = true; }
    }
    void wrote(int32_t result) {
        writing_ = false;
        if (result != int32_t(piece_)) { enaga::log("B12 PREP FAILED"); done_ = true; return; }
        written_ += piece_;
    }

    static const char *path(int file) {
        static char text[64];
        int n = 0;
        for (const char *p = files::data_folder(); *p; p++) text[n++] = *p;
        for (const char *p = "/F"; *p; p++) text[n++] = *p;
        text[n++] = char('0' + file / 10);
        text[n++] = char('0' + file % 10);
        for (const char *p = ".WAV"; *p; p++) text[n++] = *p;
        text[n] = 0;
        return text;
    }

    // A new phase of kSeeks moves: by seek(), or by close and open (reopen).
    void start(uint32_t ms, bool reopen) {
        reopen_ = reopen;
        count_ = 0;
        total_ = max_ = open_total_ = open_max_ = 0;
        gap_ = 0;
        phase_++;
        if (phase_ == 1) { stream_.open(path(0), 44, ring_, kRing); asked_ = ms; waiting_ = true; count_ = -1; return; }
        move(ms);
    }

    void move(uint32_t ms) {                                 // the next scattered offset, on a frame
        seed_ = seed_ * 1664525u + 1013904223u;
        const uint32_t offset = 44 + ((seed_ >> 8) % (kFile - 44 - kRing)) / 4 * 4;
        if (reopen_) {
            stream_.close();
            const uint32_t before = enaga::ms();
            stream_.open(path(0), offset, ring_, kRing);
            const uint32_t took = enaga::ms() - before;
            open_total_ += took;
            if (took > open_max_) open_max_ = took;
        } else {
            stream_.seek(offset);
        }
        asked_ = ms;
        waiting_ = true;
    }

    bool seeking(uint32_t ms) {                              // true while this phase's moves go on
        if (waiting_) {
            if (!stream_.ready()) return true;
            waiting_ = false;
            if (count_ >= 0) {
                const uint32_t took = ms - asked_;
                total_ += took;
                if (took > max_) max_ = took;
            }
            count_++;
        }
        if (count_ < kSeeks) { move(ms); return true; }
        return false;
    }

    void play() {
        for (int i = 0; i < kPlay; i++) others_[i].open(path(1 + i), 44, rings_[i], kRing);
        phase_++;
    }

    uint32_t underruns() const {
        uint32_t n = 0;
        for (int i = 0; i < kPlay; i++) n += others_[i].status().underruns;
        return n;
    }

    void save() {
        uint8_t *data = new uint8_t[kSave];
        for (uint32_t i = 0; i < kSave; i++) data[i] = uint8_t(i * 29);
        char where[64];
        int n = 0;
        for (const char *p = files::data_folder(); *p; p++) where[n++] = *p;
        for (const char *p = "/B12.BIN"; *p; p++) where[n++] = *p;
        where[n] = 0;
        under_ = underruns();
        const uint32_t before = enaga::ms();
        const int32_t r = files::save(where, data, kSave);
        const uint32_t took = enaga::ms() - before, und = underruns() - under_;
        files::remove(where);
        delete[] data;
        if (r != ENAGA_FILE_OK) { enaga::log("B12 SAVE FAILED"); finish(); return; }
        char text[40] = "B12 SAVE ";
        int k = 9;
        k = put(text, k, took);
        k = word(text, k, " UND ");
        k = put(text, k, und);
        k = word(text, k, " GAP ");
        k = put(text, k, took);
        text[k] = 0;
        enaga::log(text);
        finish();
    }

    void finish() {
        playing_ = false;
        for (int i = 0; i < kPlay; i++) others_[i].close();
        stream_.close();
        enaga::log("B12 done");
        done_ = true;
    }

    void line(const char *name) {
        char text[64] = "B12 ";
        int k;
        if (reopen_) {                                       // a line of its own: the log keeps 39 characters
            k = word(text, 4, "OPEN ");
            k = put(text, k, open_total_);
            text[k++] = ' ';
            k = put(text, k, open_max_);
            text[k] = 0;
            enaga::log(text);
        }
        k = word(text, 4, name);
        text[k++] = ' ';
        k = put(text, k, kSeeks);
        k = word(text, k, " RDY ");
        k = put(text, k, total_);
        text[k++] = ' ';
        k = put(text, k, max_);
        if (playing_) {
            k = word(text, k, " UND ");
            k = put(text, k, underruns() - under_);
        }
        k = word(text, k, " GAP ");
        k = put(text, k, gap_);
        text[k] = 0;
        enaga::log(text);
    }

    static int word(char *text, int k, const char *w) { while (*w) text[k++] = *w++; return k; }
    static int put(char *text, int k, uint32_t v) {
        char d[12];
        int n = 0;
        do { d[n++] = char('0' + v % 10); v /= 10; } while (v);
        while (n) text[k++] = d[--n];
        return k;
    }

    files::Stream stream_, others_[kPlay];
    files::File file_;
    uint8_t *ring_ = nullptr, *rings_[kPlay] = {}, *chunk_ = nullptr;
    volatile bool playing_ = false;
    bool done_ = false, waiting_ = false, reopen_ = false, writing_ = false;
    int phase_ = 0, count_ = 0, prep_ = 0;
    uint32_t written_ = 0, piece_ = 0;
    uint32_t seed_ = 12345, asked_ = 0, total_ = 0, max_ = 0, open_total_ = 0, open_max_ = 0, gap_ = 0, last_ = 0, under_ = 0;
};

ENAGA_APP(SeekBench)
