// Stress run (tests/unit/stress.py): everything an app does with the card at once, for kSeconds, every sample checked.
// - Player A: wav::StreamPlayer on S24.WAV (24-bit stereo, every sample known), looping half a second in its middle.
//   Rings as docs/api.md advises while the card is written: 256 KiB (0.9 s) for each player, 1 MiB for the recording.
// - Player B: another StreamPlayer on the same file, sent to a new place every kSeekMs (seek), timed to ready.
// - A recording (wav::Writer, 24-bit stereo) of a known pattern to R.WAV, read back after the run with
//   Loader::load_region a part at a time, every sample compared.
// - Every kLoadMs a region of S24.WAV loaded (Loader::load_region, 12,000 frames), compared; every kSaveMs a
//   256 KiB file written in the background (File::write), as a project save.
// - audio() takes half the block (a spin after its work), and its output is a 750 Hz tone at -12 dB on both
//   channels (one cycle a 64-frame block), for the computer to record over USB audio and look for glitches.
// - The panel's raw pad readings (about 3,930 a second) timed from event_ms() to on_pad, as tests/apps/cardcap.
// All files are in the app's own folder; S24.WAV (5.76 MB) is made once and kept. Log lines (39 characters at most):
//   "ST ready", "ST PREP <ms>" or "ST PREP KEPT", "ST RUN <s>", every kReportMs "ST T<s> U<a> <b> M<m> L<lost>",
//   then "ST A M<mismatches> U<underruns> LAPS <n>", "ST B M<m> U<u> SEEK <n> <mean ms> <max ms>",
//   "ST REC <frames> LOST <frames>", "ST LOAD <n> BAD <n> MAX <ms>", "ST SAVE <n> BAD <n> MAX <ms>",
//   "ST GAP <ms> OVR <n> AL <mean> <max>" (the longest time between update() calls; audio overruns; audio load,
//   per mille), "ST LAG <mean, tenths of ms> <max ms> N <n> LATE <n over 5 ms>", "ST CHECK <frames> M<mismatches>",
//   "ST CALL <load ms> <open ms> <close ms> G<gaps over 20 ms>" (the longest time in the app's own calls that wait
//   for the card: load_region's start, the save's open and its close), "ST DONE"; "ST FAIL <what> <code>" on an
//   error. With SMALL.TXT in the folder (the emulator): a 2 s file, 6 s run.
// The mix, from the name the app is sent as (its data folder's last part, 8 letters at most): STRESS as above;
// letters after it change it, to find what a unit's underruns come from (unit session 40): Q a 120 s run, T tight
// rings (64 KiB for the players, 256 KiB for the recording, as in unit sessions 39 to 41, which underran), S no
// saves, L no region loads. "ST MIX <letters>" says which.
#include <enaga/app.hpp>
#include <enaga/files.hpp>
#include <enaga/wav.hpp>

#include <cstdint>

namespace {
namespace wav = enaga::wav;
namespace files = enaga::files;

constexpr uint32_t kSaveBytes = 1u << 18, kRegion = 12000;
constexpr uint32_t kCheckFrames = 48000, kBurn = 500;      // per mille of the block

uint32_t value(uint32_t j) { return (j * 7919u + (j >> 11) * 13u) & 0xFFFFFFu; }   // sample j, interleaved

float expected(uint32_t j) {                                // tests/apps/looper's
    uint32_t v = value(j);
    uint8_t b[3] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)};
    float f;
    enaga_pcm_to_float(b, enaga_pcm_format(wav::pcm, 24), 1, &f, 1);
    return f;
}

void put3(uint8_t *p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); }

inline uint32_t tscl() {
    uint32_t t;
    asm volatile("mvc .s2 TSCL, %0" : "=b"(t));
    return t;
}

struct Line {                                               // a log line, built up
    char text[48];
    int n = 0;
    Line &operator<<(const char *s) { while (*s && n < 46) text[n++] = *s++; return *this; }
    Line &operator<<(uint32_t v) {
        char d[12];
        int k = 0;
        do { d[k++] = char('0' + v % 10); v /= 10; } while (v);
        while (k && n < 46) text[n++] = d[--k];
        return *this;
    }
    Line &operator<<(int32_t v) { if (v < 0) { *this << "-"; v = -v; } return *this << uint32_t(v); }
    void log() { text[n] = 0; enaga::log(text); }
};
}  // namespace

class Stress : public enaga::App {
public:
    bool init() override {
        const char *folder = files::data_folder();
        files::make_folder(folder);
        mix(folder);
        path(small_, "/SMALL.TXT");
        files::Info info{};
        if (files::info(small_, info) == ENAGA_FILE_OK) {
            file_frames_ = 96000; seconds_ = 6; seek_ms_ = 1000; load_ms_ = 2000; save_ms_ = 3000; report_ms_ = 2000;
        }
        path(source_, "/S24.WAV");
        path(record_, "/R.WAV");
        path(save_, "/P.BIN");
        ring_a_ = new uint8_t[ring_];
        ring_a2_ = new uint8_t[ring_];
        ring_b_ = new uint8_t[ring_];
        record_ring_ = new uint8_t[record_ring_bytes_];
        save_data_ = new uint8_t[kSaveBytes];
        for (uint32_t k = 0; k < kSaveBytes; k++) save_data_[k] = uint8_t(k * 13 + k / 509);
        for (int i = 0; i < 64; i++) {                      // 750 Hz: one cycle each 64 frames
            const float x = float(i) * (2.0f * 3.14159265f / 64.0f);   // sin by its series, on [-pi/2, pi/2]
            const float y = x <= 1.5707963f ? x : x <= 4.712389f ? 3.14159265f - x : x - 6.2831853f, y2 = y * y;
            tone_[i] = 0.25f * y * (1.0f - y2 / 6.0f * (1.0f - y2 / 20.0f * (1.0f - y2 / 42.0f)));
        }
        const uint32_t want = 44 + file_frames_ * 6;
        if (files::info(source_, info) == ENAGA_FILE_OK && info.size == want) {
            enaga::log("ST PREP KEPT");
            phase_ = start_players;
        } else {
            wav::Format f;
            f.bits = 24;
            int32_t r = prep_.create(source_, f, record_ring_, record_ring_bytes_);
            if (r != ENAGA_FILE_OK) return fail("PREP", r);
            phase_ = prep;
        }
        enaga::log("ST ready");
        phase_started_ = enaga::ms();
        return true;
    }

    void update(uint32_t now) override {
        if (phase_ == running && now - last_update_ > gap_) gap_ = now - last_update_;
        if (phase_ == running && now - last_update_ > 20) gaps20_++;
        last_update_ = now;
        switch (phase_) {
        case prep: prep_step(now); break;
        case start_players: start_step(now); break;
        case running: run_step(now); break;
        case checking: break;                               // the Loader's callbacks move it on
        default: break;
        }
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
        for (uint32_t i = 0; i < frames; i++) out[2 * i] = out[2 * i + 1] = tone_[(tone_at_ + i) & 63];
        tone_at_ += frames;
        if (!audio_on_) return;
        float l[64], r[64];
        if (a_on_) {                                        // the loop, as tests/apps/looper checks it
            const uint32_t under = a_.underruns();
            int made = a_.render(l, r, int(frames), 1.0f);
            if (a_.underruns() != under) a_under_ = a_under_ + 1;
            const uint32_t start = a_.loop_start(), end = a_.loop_end();
            uint32_t next = a_next_, mism = 0, laps = 0;
            for (int i = 0; i < made; i++) {
                if (l[i] != expected(2 * next) || r[i] != expected(2 * next + 1)) mism++;
                if (++next == end) { next = start; laps++; }
            }
            a_next_ = next;
            a_mism_ = a_mism_ + mism;
            a_laps_ = a_laps_ + laps;
        }
        if (b_on_) {
            const uint32_t under = b_.underruns();
            int made = b_.render(l, r, int(frames), 1.0f);
            if (b_.underruns() != under) b_under_ = b_under_ + 1;
            uint32_t next = b_next_, mism = 0;
            for (int i = 0; i < made; i++, next++)
                if (l[i] != expected(2 * next) || r[i] != expected(2 * next + 1)) mism++;
            b_next_ = next;
            b_mism_ = b_mism_ + mism;
        }
        uint8_t bytes[64 * 6];                              // the recording: the pattern, from where it got to
        for (uint32_t i = 0; i < 2 * frames; i++) put3(bytes + 3 * i, value(rec_next_ + i));
        rec_next_ += 2 * rec_.write_bytes(bytes, frames * 6);
        while (tscl() - entry < kBurn * 496u) {}            // 496 cycles: a thousandth of the 64-frame block
    }

private:
    enum Phase : uint8_t { prep, start_players, running, checking, done };

    // S24.WAV, written from the main loop through a Writer.
    void prep_step(uint32_t now) {
        uint8_t bytes[512 * 6];
        while (prep_frames_ < file_frames_) {
            uint32_t n = file_frames_ - prep_frames_ < 512 ? file_frames_ - prep_frames_ : 512;
            for (uint32_t i = 0; i < 2 * n; i++) put3(bytes + 3 * i, value(2 * prep_frames_ + i));
            uint32_t took = prep_.write_bytes(bytes, n * 6);
            prep_frames_ += took;
            if (took < n) return;                           // the ring is full: on in the next pass
        }
        int32_t r = prep_.close();
        if (r != ENAGA_FILE_OK) return void(fail("PREP CLOSE", r));
        (Line() << "ST PREP " << (now - phase_started_)).log();
        phase_ = start_players;
    }

    void start_step(uint32_t now) {
        if (!opened_) {
            opened_ = true;
            int32_t r = a_.open(source_, ring_a_, ring_);
            if (r == ENAGA_FILE_OK) r = b_.open(source_, ring_b_, ring_);
            if (r != ENAGA_FILE_OK) return void(fail("OPEN", r));
            wav::Format f;
            f.bits = 24;
            r = rec_.create(record_, f, record_ring_, record_ring_bytes_);
            if (r != ENAGA_FILE_OK) return void(fail("REC", r));
            return;
        }
        if (!looped_ && a_.state() == wav::StreamPlayer::filling) {
            looped_ = true;
            const uint32_t start = file_frames_ / 2;
            int32_t r = a_.loop(start, start + 24000, ring_a2_, ring_);
            if (r != ENAGA_FILE_OK) return void(fail("LOOP", r));
        }
        if (!looped_ || !a_.ready() || !b_.ready()) return;
        a_on_ = true;
        b_on_ = true;
        audio_on_ = true;
        phase_ = running;
        run_started_ = last_seek_ = last_load_ = last_save_ = last_report_ = now;
        overruns_at_start_ = enaga::audio_overruns();
        enaga::audio_load_max(true);
        (Line() << "ST RUN " << seconds_).log();
    }

    void run_step(uint32_t now) {
        load_sum_ += enaga::audio_load_average();
        load_n_++;
        if (seeking_ && b_.ready()) {                       // the seek's ring has filled: play from there
            const uint32_t ms = now - seek_at_;
            seek_sum_ += ms;
            if (ms > seek_max_) seek_max_ = ms;
            seeks_++;
            b_next_ = seek_to_;
            b_on_ = true;
            seeking_ = false;
        }
        if (!seeking_ && now - last_seek_ >= seek_ms_) {
            last_seek_ = now;
            seek_to_ = random() % (file_frames_ - seek_ms_ * 48u - 12000u);   // never to the end before the next
            b_on_ = false;
            int32_t r = b_.seek(seek_to_);
            if (r != ENAGA_FILE_OK) return void(fail("SEEK", r));
            seeking_ = true;
            seek_at_ = now;
        }
        if (loads_on_ && !loader_.busy() && now - last_load_ >= load_ms_) {
            last_load_ = now;
            load_first_ = random() % (file_frames_ - kRegion);
            load_at_ = now;
            const uint32_t before = enaga::ms();
            int32_t r = loader_.load_region<&Stress::region_loaded>(source_, load_first_, kRegion, part_, this,
                                                                    wav::Loader::keep_rate);
            took(call_load_, before);
            if (r != ENAGA_FILE_OK) loads_bad_++;
        }
        if (saves_on_ && !saving_ && now - last_save_ >= save_ms_) {
            last_save_ = now;
            save_at_ = now;
            const uint32_t before = enaga::ms();
            int32_t r = save_file_.open(save_, ENAGA_FILE_WRITE);
            took(call_open_, before);
            if (r == ENAGA_FILE_OK) r = save_file_.write<&Stress::saved>(save_data_, kSaveBytes, this);
            if (r < 0) { save_file_.close(); saves_bad_++; } else saving_ = true;
        }
        if (now - last_report_ >= report_ms_) {
            last_report_ = now;
            (Line() << "ST T" << (now - run_started_) / 1000u << " U" << a_under_ << " " << b_under_ << " M"
                    << (a_mism_ + b_mism_) << " L" << rec_.frames_lost()).log();
        }
        if (int32_t(now - run_started_) >= int32_t(seconds_ * 1000u) && !loader_.busy() && !saving_ && !seeking_)
            finish_run();
    }

    void region_loaded(int32_t result) {
        const uint32_t ms = enaga::ms() - load_at_;
        if (ms > load_max_) load_max_ = ms;
        loads_++;
        bool bad = result != int32_t(kRegion) || part_.channels() != 2;
        for (uint32_t f = 0; !bad && f < kRegion; f++)
            bad = part_.data()[2 * f] != expected(2 * (load_first_ + f)) ||
                  part_.data()[2 * f + 1] != expected(2 * (load_first_ + f) + 1);
        if (bad) loads_bad_++;
        part_.release();
    }

    void saved(int32_t result) {
        const uint32_t before = enaga::ms();
        const int32_t closed = save_file_.close();
        took(call_close_, before);
        if (closed != ENAGA_FILE_OK || result != int32_t(kSaveBytes)) saves_bad_++;
        const uint32_t ms = enaga::ms() - save_at_;
        if (ms > save_max_) save_max_ = ms;
        saves_++;
        saving_ = false;
    }

    void finish_run() {
        audio_on_ = false;                                  // audio stops touching the players and the recording
        a_on_ = false;
        b_on_ = false;
        const uint32_t overruns = enaga::audio_overruns() - overruns_at_start_, load_max = enaga::audio_load_max();
        int32_t r = rec_.close();
        if (r != ENAGA_FILE_OK) fail("REC CLOSE", r);
        a_.close();
        b_.close();
        (Line() << "ST A M" << a_mism_ << " U" << a_under_ << " LAPS " << a_laps_).log();
        (Line() << "ST B M" << b_mism_ << " U" << b_under_ << " SEEK " << seeks_ << " "
                << (seeks_ ? seek_sum_ / seeks_ : 0u) << " " << seek_max_).log();
        (Line() << "ST REC " << rec_.frames() << " LOST " << rec_.frames_lost()).log();
        (Line() << "ST LOAD " << loads_ << " BAD " << loads_bad_ << " MAX " << load_max_).log();
        (Line() << "ST SAVE " << saves_ << " BAD " << saves_bad_ << " MAX " << save_max_).log();
        (Line() << "ST GAP " << gap_ << " OVR " << overruns << " AL " << uint32_t(load_n_ ? load_sum_ / load_n_ : 0)
                << " " << load_max).log();
        (Line() << "ST LAG " << uint32_t(lag_count_ ? lag_sum_ * 10 / lag_count_ : 0) << " " << lag_max_ << " N "
                << lag_count_ << " LATE " << lag_over5_).log();
        (Line() << "ST CALL " << call_load_ << " " << call_open_ << " " << call_close_ << " G" << gaps20_).log();
        rec_frames_ = rec_.frames();
        phase_ = checking;
        check_next();
    }

    // The recording read back a part at a time.
    void check_next() {
        if (check_at_ >= rec_frames_) {
            (Line() << "ST CHECK " << check_at_ << " M" << check_mism_).log();
            enaga::log("ST DONE");
            phase_ = done;
            return;
        }
        int32_t r = loader_.load_region<&Stress::checked>(record_, check_at_, kCheckFrames, part_, this,
                                                          wav::Loader::keep_rate);
        if (r != ENAGA_FILE_OK) { fail("CHECK", r); enaga::log("ST DONE"); phase_ = done; }
    }

    void checked(int32_t result) {
        if (result <= 0) { fail("CHECK", result); enaga::log("ST DONE"); phase_ = done; return; }
        const float *d = part_.data();
        for (uint32_t i = 0; i < 2 * uint32_t(result); i++)
            if (d[i] != expected(2 * check_at_ + i)) check_mism_++;
        check_at_ += uint32_t(result);
        part_.release();
        check_next();
    }

    // The mix from the folder's last part, "STRESS" and letters (above).
    void mix(const char *folder) {
        const char *name = folder;
        for (const char *p = folder; *p; p++) if (*p == '/') name = p + 1;
        const char *letters = name;
        for (const char *w = "STRESS"; *w && *letters == *w; w++) letters++;
        for (const char *p = letters; *p; p++) {
            if (*p == 'Q') seconds_ = 120;
            if (*p == 'T') { ring_ = 1u << 16; record_ring_bytes_ = 1u << 18; }
            if (*p == 'S') saves_on_ = false;
            if (*p == 'L') loads_on_ = false;
        }
        (Line() << "ST MIX " << (*letters ? letters : "-")).log();
    }
    void took(uint32_t &longest, uint32_t since) {
        const uint32_t ms = enaga::ms() - since;
        if (ms > longest) longest = ms;
    }
    bool fail(const char *what, int32_t code) {
        (Line() << "ST FAIL " << what << " " << code).log();
        return false;
    }
    void path(char *out, const char *name) {
        int n = 0;
        for (const char *p = files::data_folder(); *p && n < 60; p++) out[n++] = *p;
        for (const char *p = name; *p; p++) out[n++] = *p;
        out[n] = 0;
    }
    uint32_t random() { seed_ = seed_ * 1664525u + 1013904223u; return seed_ >> 8; }

    char small_[80] = {}, source_[80] = {}, record_[80] = {}, save_[80] = {};
    uint32_t ring_ = 1u << 18, record_ring_bytes_ = 1u << 20;
    bool loads_on_ = true, saves_on_ = true;
    uint32_t call_load_ = 0, call_open_ = 0, call_close_ = 0, gaps20_ = 0;
    uint32_t file_frames_ = 960000, seconds_ = 300, seek_ms_ = 2000, load_ms_ = 5000, save_ms_ = 10000,
             report_ms_ = 30000;
    Phase phase_ = prep;
    wav::Writer prep_, rec_;
    wav::StreamPlayer a_, b_;
    wav::Loader loader_;
    enaga::dsp::Sample part_;
    files::File save_file_;
    uint8_t *ring_a_ = nullptr, *ring_a2_ = nullptr, *ring_b_ = nullptr, *record_ring_ = nullptr, *save_data_ = nullptr;
    float tone_[64] = {};
    bool opened_ = false, looped_ = false, seeking_ = false, saving_ = false;
    volatile bool audio_on_ = false, a_on_ = false, b_on_ = false;
    uint32_t tone_at_ = 0, prep_frames_ = 0, seed_ = 12345;
    // audio's counters: read in the main context, written only in audio
    volatile uint32_t a_mism_ = 0, a_under_ = 0, a_laps_ = 0, a_next_ = 0, b_mism_ = 0, b_under_ = 0, b_next_ = 0,
                      rec_next_ = 0;
    uint32_t phase_started_ = 0, run_started_ = 0, last_update_ = 0, gap_ = 0, overruns_at_start_ = 0;
    uint32_t last_seek_ = 0, seek_at_ = 0, seek_to_ = 0, seeks_ = 0, seek_sum_ = 0, seek_max_ = 0;
    uint32_t last_load_ = 0, load_at_ = 0, load_first_ = 0, loads_ = 0, loads_bad_ = 0, load_max_ = 0;
    uint32_t last_save_ = 0, save_at_ = 0, saves_ = 0, saves_bad_ = 0, save_max_ = 0, last_report_ = 0;
    uint64_t load_sum_ = 0, lag_sum_ = 0;
    uint32_t load_n_ = 0, lag_count_ = 0, lag_max_ = 0, lag_over5_ = 0;
    uint32_t rec_frames_ = 0, check_at_ = 0, check_mism_ = 0;
};

ENAGA_APP(Stress)
