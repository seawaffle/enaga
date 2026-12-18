// Capacity benchmark, B4 (docs/benchmark-plan.md): how many card streams play and record at once while the audio
// runs. On a unit; the emulator's card has no real timing, so there it only shows the app works.
//
// 1. PREP: 16 files of 32 s of 16-bit stereo (6,144,000 bytes each, 98 MB in all) in the app's own folder,
//    data_folder() (/ENAGA/DATA/CARDCAP when installed, /ENAGA/DATA/TRY/<name> when sent from RAM), F00.WAV to
//    F15.WAV, written 64 KiB at a time; files already there at that size are kept. Each starts with a WAV header
//    (16-bit stereo at 44.1 kHz) in its first 44 bytes, for the runs through wav::StreamPlayer; the raw runs read
//    it as data, which they don't look at.
//    Logs each file's write time: the card's write speed for long files.
// 2. RUN: each configuration in kRuns in turn: N playback streams (rings of RING bytes) from different files, and K
//    recordings (wav::Writer, BITS-bit stereo; up to 8) of the output to R0.WAV ... in the same folder, for kSeconds once
//    every stream is ready. Logs three lines a run (the log keeps 39 characters a line): "B4 RUN P<n> R<ring>K
//    K<k>x<bits>", "B4 RDY <slowest open-to-ready ms> UND <underruns, all streams> LOST <frames the recordings
//    lost>", "B4 LOAD <average> <max> OVR <overruns>". The last four runs also spin in audio() to 80 % of the block
//    (" L800" on their RUN line), as a heavy app's callback would take it. The runs marked " SP" play through
//    wav::StreamPlayer instead, converted from 44.1 kHz to 48 kHz, into a scratch buffer (not the output: the
//    files are a test pattern).
//    " W" (tests/apps/cardload's runs): the streams start at byte 44, as a WAV file's samples do, so no read of 8 KiB
//    ends on a sector. GAP on the LOAD line: the longest time between two update() calls, in ms.
//    After it, "B4 LAG <mean> <max> N <readings> OVER5 <readings>": how long the panel's raw pad readings (about
//    3,930 a second, touched or not) waited between arriving (event_ms()) and reaching on_pad, the mean in tenths of a
//    ms and the rest in whole ms: what a busy card adds to a pad hit's lateness.
// Lines start "B4 "; "B4 done" at the end. Nothing is written outside the app's own folder.
// With SMALL.TXT in that folder (the emulator's check), files of 1 s and runs of 2 s instead.
#include <enaga/app.hpp>
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

namespace {

constexpr int kFiles = 16;
constexpr uint32_t kChunk = 64u * 1024u;
constexpr int kMaxRecord = 8;

// burn: audio() spins to this load, per mille; player: the playback through wav::StreamPlayer; wav: streams from byte 44
struct Run { int play; uint32_t ring; int record; int bits; uint32_t burn = 0; bool player = false, wav = false; };
#ifdef CARD_LOAD                                         // tests/apps/cardload
const Run kRuns[] = {
    {16, 1u << 18, 0, 16, 0, false, true}, {8, 1u << 18, 8, 16, 0, false, true},
    {8, 1u << 18, 0, 16, 500, false, true}, {16, 1u << 18, 0, 16, 500, false, true},
    {8, 1u << 18, 2, 16, 500, false, true}, {8, 1u << 18, 4, 24, 500, false, true},
    {8, 1u << 18, 0, 16, 650, false, true}, {16, 1u << 18, 0, 16, 650, false, true},
    {8, 1u << 18, 2, 16, 650, false, true}, {8, 1u << 18, 4, 24, 650, false, true},
    {8, 1u << 18, 0, 16, 800, false, true}, {16, 1u << 18, 0, 16, 800, false, true},
    {8, 1u << 18, 2, 16, 800, false, true}, {8, 1u << 18, 4, 24, 800, false, true},
    {8, 1u << 18, 0, 16, 800},                           // as session 26 measured it: from the file's start
    {8, 1u << 16, 0, 16, 800, false, true},              // small rings: reads of 16 KiB at most
    {16, 1u << 16, 0, 16, 500, false, true},
    {8, 1u << 18, 2, 16, 650, true},
};
#else
const Run kRuns[] = {
    {1, 1u << 16, 0, 16}, {2, 1u << 16, 0, 16}, {4, 1u << 16, 0, 16}, {8, 1u << 16, 0, 16},
    {12, 1u << 16, 0, 16}, {16, 1u << 16, 0, 16}, {16, 1u << 18, 0, 16},
    {8, 1u << 18, 1, 16}, {8, 1u << 18, 2, 16}, {8, 1u << 18, 4, 16}, {8, 1u << 18, 2, 24}, {4, 1u << 18, 4, 24},
    {0, 1u << 18, 4, 24}, {8, 1u << 18, 4, 24}, {0, 1u << 18, 8, 16}, {8, 1u << 18, 8, 16},
    // With the audio callback taking 80 % of each block, as a heavy app's does: the main loop, which moves the card's
    // data, then runs only between callbacks.
    {8, 1u << 18, 0, 16, 800}, {16, 1u << 18, 0, 16, 800}, {8, 1u << 18, 2, 16, 800}, {8, 1u << 18, 4, 24, 800},
    // Through wav::StreamPlayer, 44.1 kHz to 48 kHz: its cost shows in the load.
    {8, 1u << 18, 0, 16, 0, true}, {8, 1u << 18, 4, 24, 0, true}, {8, 1u << 18, 2, 16, 800, true},
};
#endif
constexpr int kRunCount = int(sizeof kRuns / sizeof kRuns[0]);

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
void name(char *out, const char *folder, char kind, int index, const char *ext) {
    append(out, folder); append(out, "/");
    *out++ = kind;
    if (kind == 'F') *out++ = char('0' + index / 10);
    *out++ = char('0' + index % 10);
    append(out, ext);
    *out = 0;
}

}  // namespace

class CardCap : public enaga::App {
public:
    bool init() override {
        const char *folder = enaga::files::data_folder();
        int i = 0;
        while (folder[i] && i < 63) { folder_[i] = folder[i]; i++; }
        folder_[i] = 0;
        enaga::files::make_folder(folder_);
        char small[96], *o = small;
        append(o, folder_); append(o, "/SMALL.TXT"); *o = 0;
        enaga::files::Info info{};
        if (enaga::files::info(small, info) == ENAGA_FILE_OK) { file_bytes_ = 48000u * 4u; seconds_ = 2; enaga::log("B4 SMALL"); }
        for (uint32_t k = 0; k < kChunk; k++) chunk_[k] = uint8_t(k * 7 + k / 251);
        enaga::wav::Format format;                         // the files' first 44 bytes: a WAV header
        format.rate = 44100;
        enaga::wav::header(header_, format, file_bytes_ - sizeof header_);
        for (int s = 0; s < kFiles; s++) rings_[s] = new uint8_t[1u << 18];
        for (int r = 0; r < kMaxRecord; r++) record_rings_[r] = new uint8_t[1u << 18];
        enaga::log("B4 ready");
        return true;
    }

    void update(uint32_t now) override {
        if (phase_ == running && now - now_ > gap_) gap_ = now - now_;
        now_ = now;
        if (phase_ == prep) prep_step();
        else if (phase_ == starting) start_step();
        else if (phase_ == running && int32_t(now - run_started_) >= int32_t(seconds_ * 1000)) finish_run();
    }

    void on_pad(int, unsigned) override {
        if (phase_ != running) return;
        const uint32_t lag = enaga::ms() - enaga::event_ms();
        lag_sum_ += lag;
        lag_count_++;
        if (lag > lag_max_) lag_max_ = lag;
        if (lag > 5) lag_over5_++;
    }

    void audio(const float *, float *out, uint32_t frames) override {
        const uint32_t entry = tscl();
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0.0f;
        if (!audio_on_) return;
        if (burn_)
            while (tscl() - entry < burn_ * 496u) {}           // 496 cycles: a thousandth of the 64-frame block
        const int play = playing_, record = recording_;
        if (player_) {
            for (uint32_t i = 0; i < ENAGA_BLOCK_FRAMES; i++) mix_l_[i] = mix_r_[i] = 0.0f;
            for (int s = 0; s < play; s++)
                players_[s].render_add(mix_l_, mix_r_, int(frames), players_[s].rate_for(0.0f), 0.1f, 0.1f);
        } else {
            for (int s = 0; s < play; s++) streams_[s].read(scratch_, frames * 4);
        }
        for (int r = 0; r < record; r++) writers_[r].write(out, frames);
    }

private:
    enum Phase { prep, starting, running, done };

    // ---- PREP ----
    void prep_step() {
        if (writing_) return;                              // a chunk is on its way
        if (!file_.is_open()) {
            if (prep_file_ == kFiles) { phase_ = starting; run_ = 0; open_run(); return; }
            char path[96];
            name(path, folder_, 'F', prep_file_, ".WAV");
            enaga::files::Info info{};
            if (enaga::files::info(path, info) == ENAGA_FILE_OK && info.size == file_bytes_) {
                log2("B4 PREP KEPT F", prep_file_, "", 0, "");
                prep_file_++;
                return;
            }
            if (file_.open(path, ENAGA_FILE_WRITE) != ENAGA_FILE_OK) { fail("B4 PREP OPEN FAILED"); return; }
            written_ = 0;
            file_started_ = now_;
        }
        if (written_ >= file_bytes_) {
            file_.close();
            log2("B4 PREP F", prep_file_, " MS ", now_ - file_started_, "");
            prep_file_++;
            return;
        }
        writing_ = true;
        const uint8_t *data = chunk_;
        if (written_ == 0) {                               // the header in place of the first 44 bytes
            for (uint32_t k = 0; k < sizeof header_; k++) first_[k] = header_[k];
            for (uint32_t k = sizeof header_; k < kChunk; k++) first_[k] = chunk_[k];
            data = first_;
        }
        piece_ = file_bytes_ - written_ < kChunk ? file_bytes_ - written_ : kChunk;
        if (file_.write<&CardCap::wrote>(data, piece_, this) != ENAGA_FILE_OK) { writing_ = false; fail("B4 PREP WRITE FAILED"); }
    }
    void wrote(int32_t result) {
        writing_ = false;
        if (result != int32_t(piece_)) { fail("B4 PREP WRITE SHORT"); return; }
        written_ += piece_;
    }

    // ---- RUN ----
    void open_run() {
        const Run &r = kRuns[run_];
        char path[96];
        for (int s = 0; s < r.play; s++) {
            name(path, folder_, 'F', s, ".WAV");
            int32_t opened = r.player ? players_[s].open(path, rings_[s], r.ring) : streams_[s].open(path, r.wav ? 44 : 0, rings_[s], r.ring);
            if (opened != ENAGA_FILE_OK) { fail("B4 STREAM OPEN FAILED"); return; }
        }
        enaga::wav::Format format;
        format.bits = uint16_t(r.bits);
        for (int k = 0; k < r.record; k++) {
            name(path, folder_, 'R', k, ".WAV");
            if (writers_[k].create(path, format, record_rings_[k], r.ring) != ENAGA_FILE_OK) { fail("B4 RECORD CREATE FAILED"); return; }
        }
        opened_ = now_;
        ready_max_ = 0;
        for (int s = 0; s < kFiles; s++) ready_at_[s] = 0;
    }

    void start_step() {
        const Run &r = kRuns[run_];
        bool all = true;
        for (int s = 0; s < r.play; s++) {
            if (ready_at_[s]) continue;
            if (r.player && players_[s].state() < 0) { fail("B4 PLAYER FAILED"); return; }
            if (r.player ? players_[s].ready() : streams_[s].ready()) {
                ready_at_[s] = now_ - opened_ + 1;
                if (ready_at_[s] > ready_max_) ready_max_ = ready_at_[s];
            } else {
                all = false;
            }
        }
        if (!all) {
            if (int32_t(now_ - opened_) > 10000) { fail("B4 STREAMS NOT READY IN 10 S"); }
            return;
        }
        for (int s = 0; s < r.play; s++) base_underruns_[s] = r.player ? 0 : streams_[s].status().underruns;
        enaga::audio_load_max(true);
        overruns_at_start_ = enaga::audio_overruns();
        playing_ = r.play;
        recording_ = r.record;
        burn_ = r.burn;
        player_ = r.player;
        audio_on_ = true;
        run_started_ = now_;
        gap_ = 0;
        lag_sum_ = lag_count_ = lag_max_ = lag_over5_ = 0;
        phase_ = running;
    }

    void finish_run() {
        const Run &r = kRuns[run_];
        audio_on_ = false;
        burn_ = 0;
        uint32_t load_max = enaga::audio_load_max(true), load_avg = enaga::audio_load_average();
        uint32_t underruns = 0, lost = 0;
        for (int s = 0; s < r.play; s++)
            underruns += r.player ? players_[s].underruns() : streams_[s].status().underruns - base_underruns_[s];
        for (int k = 0; k < r.record; k++) lost += writers_[k].frames_lost();
        playing_ = 0;
        recording_ = 0;
        for (int s = 0; s < r.play; s++) {
            streams_[s].close();
            players_[s].close();
        }
        for (int k = 0; k < r.record; k++) writers_[k].close();
        char text[48], *out = text;                        // the log keeps 39 characters a line
        append(out, "B4 RUN P"); append(out, uint32_t(r.play)); append(out, " R"); append(out, r.ring / 1024u);
        append(out, "K K"); append(out, uint32_t(r.record)); append(out, "x"); append(out, uint32_t(r.bits));
        if (r.burn) { append(out, " L"); append(out, r.burn); }
        if (r.player) append(out, " SP");
        if (r.wav) append(out, " W");
        *out = 0;
        enaga::log(text);
        out = text;
        append(out, "B4 RDY "); append(out, ready_max_); append(out, " UND "); append(out, underruns);
        append(out, " LOST "); append(out, lost);
        *out = 0;
        enaga::log(text);
        out = text;
        append(out, "B4 LOAD "); append(out, load_avg); append(out, " "); append(out, load_max);
        append(out, " OVR "); append(out, enaga::audio_overruns() - overruns_at_start_);
        append(out, " GAP "); append(out, gap_);
        *out = 0;
        enaga::log(text);
        out = text;
        append(out, "B4 LAG "); append(out, lag_count_ ? uint32_t(10ull * lag_sum_ / lag_count_) : 0u);
        append(out, " "); append(out, lag_max_); append(out, " N "); append(out, lag_count_);
        append(out, " OVER5 "); append(out, lag_over5_);
        *out = 0;
        enaga::log(text);
        if (++run_ == kRunCount) { phase_ = done; enaga::log("B4 done"); return; }
        phase_ = starting;
        open_run();
    }

    void fail(const char *what) {
        audio_on_ = false;
        playing_ = 0;
        recording_ = 0;
        enaga::log(what);
        enaga::log("B4 done");
        phase_ = done;
    }

    void log2(const char *a, uint32_t b, const char *c, uint32_t d, const char *e) {
        char text[96], *out = text;
        append(out, a); append(out, b); append(out, c);
        if (*c) append(out, d);
        append(out, e);
        *out = 0;
        enaga::log(text);
    }

    char folder_[64] = {};
    uint32_t file_bytes_ = 32u * 48000u * 4u, seconds_ = 20;
    Phase phase_ = prep;
    enaga::files::File file_;
    bool writing_ = false;
    int prep_file_ = 0;
    uint32_t written_ = 0, piece_ = 0, file_started_ = 0, now_ = 0;
    uint8_t chunk_[kChunk], first_[kChunk];
    uint8_t header_[enaga::wav::Writer::header_bytes] = {};
    uint8_t *rings_[kFiles] = {}, *record_rings_[kMaxRecord] = {};
    enaga::files::Stream streams_[kFiles];
    enaga::wav::StreamPlayer players_[kFiles];
    enaga::wav::Writer writers_[kMaxRecord];
    uint32_t ready_at_[kFiles] = {}, base_underruns_[kFiles] = {};
    uint32_t opened_ = 0, ready_max_ = 0, run_started_ = 0, overruns_at_start_ = 0, gap_ = 0;
    uint64_t lag_sum_ = 0;
    uint32_t lag_count_ = 0, lag_max_ = 0, lag_over5_ = 0;
    int run_ = 0;
    volatile bool audio_on_ = false;
    volatile int playing_ = 0, recording_ = 0;
    volatile uint32_t burn_ = 0;
    volatile bool player_ = false;
    uint8_t scratch_[ENAGA_BLOCK_FRAMES * 4];
    float mix_l_[ENAGA_BLOCK_FRAMES], mix_r_[ENAGA_BLOCK_FRAMES];
};

ENAGA_APP(CardCap)
