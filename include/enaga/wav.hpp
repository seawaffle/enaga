// Enaga: WAV files. parse() finds the format and the sample data in the first bytes of a file; header() makes
// the 44 bytes that start a PCM or float file, for a recording (Stream::create reserves them, Stream::close
// writes them with the final size); Writer records a file from audio() with both done for it; Loader reads a
// whole file into a dsp::Sample in the background.
//
//     uint8_t head[512];                                   // read from the file's start (File::read, read_all)
//     enaga::wav::Format wav;
//     if (enaga::wav::parse(head, got, wav) && wav.encoding == enaga::wav::pcm && wav.bits == 16) ...
//
// The fields are read byte by byte: WAV is packed, and the C674x silently rounds a misaligned word access down.
#pragma once

#include <atomic>
#include <cstdint>

#include <enaga/dsp/sample.hpp>
#include <enaga/files.hpp>

namespace enaga::wav {

enum Encoding : uint16_t { pcm = 1, floating = 3 };

struct Format {
    uint16_t encoding = pcm;       // pcm (8-bit unsigned, 16/24/32-bit signed) or floating (32-bit)
    uint16_t channels = 2;
    uint32_t rate = 48000;
    uint16_t bits = 16;
    uint32_t data_offset = 0;      // where the samples start in the file
    uint32_t data_bytes = 0;       // how many bytes of them (a header still being written may say 0)
    uint32_t frame_bytes() const { return uint32_t(channels) * (bits / 8u); }
};

namespace detail {
inline uint32_t u16(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8; }
inline uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }
inline void put16(uint8_t *p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
inline bool tag(const uint8_t *p, const char *t) { return p[0] == t[0] && p[1] == t[1] && p[2] == t[2] && p[3] == t[3]; }
}  // namespace detail

// True for a RIFF WAVE whose "fmt " chunk and the start of its "data" chunk lie in the `bytes` given, in a
// format listed above (WAVE_FORMAT_EXTENSIBLE included, by its sub-format).
inline bool parse(const void *start, uint32_t bytes, Format &out) {
    using namespace detail;
    const uint8_t *p = static_cast<const uint8_t *>(start);
    if (bytes < 12 || !tag(p, "RIFF") || !tag(p + 8, "WAVE")) return false;
    bool have_format = false;
    for (uint32_t at = 12; at < bytes && bytes - at >= 8;) {
        uint32_t size = u32(p + at + 4), body = at + 8;
        if (tag(p + at, "fmt ")) {
            if (size < 16 || body + 16 > bytes) return false;
            out.encoding = uint16_t(u16(p + body));
            if (out.encoding == 0xFFFE && size >= 40 && body + 26 <= bytes) out.encoding = uint16_t(u16(p + body + 24));
            out.channels = uint16_t(u16(p + body + 2));
            out.rate = u32(p + body + 4);
            out.bits = uint16_t(u16(p + body + 14));
            have_format = true;
        } else if (tag(p + at, "data")) {
            if (!have_format) return false;
            out.data_offset = body;
            out.data_bytes = size;
            bool known = out.encoding == pcm ? out.bits == 8 || out.bits == 16 || out.bits == 24 || out.bits == 32
                                             : out.encoding == floating && out.bits == 32;
            return known && out.channels > 0;
        }
        if (size > 0xFFFFFFFFu - body - 1) return false;
        at = body + size + (size & 1);            // chunks are padded to even sizes
    }
    return false;
}

// The 44-byte header of a file holding `data_bytes` of samples in `format` (data_offset is ignored: 44).
inline void header(uint8_t out[44], const Format &format, uint32_t data_bytes) {
    using namespace detail;
    const char *riff = "RIFF", *wave = "WAVEfmt ", *data = "data";
    for (int i = 0; i < 4; i++) out[i] = uint8_t(riff[i]);
    put32(out + 4, 36 + data_bytes);
    for (int i = 0; i < 8; i++) out[8 + i] = uint8_t(wave[i]);
    put32(out + 16, 16);
    put16(out + 20, format.encoding);
    put16(out + 22, format.channels);
    put32(out + 24, format.rate);
    put32(out + 28, format.rate * format.frame_bytes());
    put16(out + 32, format.frame_bytes());
    put16(out + 34, format.bits);
    for (int i = 0; i < 4; i++) out[36 + i] = uint8_t(data[i]);
    put32(out + 40, data_bytes);
}

// Loader's, Writer's and StreamPlayer's errors, besides the file service's ENAGA_FILE_* codes (which stay above
// -64); files::error_name names them.
enum Error : int32_t {
    not_wav = -64,                  // not a RIFF WAVE in a format parse() knows, no sample data, or a rate
                                    // outside Loader::min_sample_rate - max_sample_rate
    no_memory = -65,                // the heap has no room for the sample
    bad_loop = -66,                 // StreamPlayer::loop: a region shorter than StreamPlayer::loop_min frames
    bad_region = -67,               // Loader::load_region: a first frame at or past the file's end, or 0 frames
};

// Records a WAV file through a stream (files::Stream): create() and close() in the main context, write() in
// audio() (or the main context, for a file rendered faster than real time; one context at a time). write() takes
// the app's float samples, interleaved, and converts them to the file's format (enaga_float_to_pcm: any of
// parse()'s, so a file read back with Loader gives the same samples). close() writes the header with the final
// size, so call it in stop() too: a recording the app never closes is left with an empty header.
//
//     enaga::wav::Writer take_;
//     enaga::wav::Format format;                              // 16-bit stereo at 48 kHz by default
//     format.bits = 24;
//     take_.create("/RECORD/TAKE1.WAV", format, ring_, 1 << 18);   // in the main context; ring_ from the heap
//     take_.write(in, frames);                                 // in audio(): the input, as it comes
//     take_.close();                                           // in the main context: the header, then closed
//
// The ring (a power of two, at least ENAGA_STREAM_RING_MIN) holds the samples until Enaga writes them to the card
// in the main loop; size it for the card's slowest moments, a few tenths of a second (256 KiB holds 0.9 s of
// 24-bit stereo). When it is full the frames that do not fit are dropped whole, and counted (frames_lost()).
class Writer {
public:
    static constexpr uint32_t header_bytes = 44;
    static constexpr uint32_t max_frame_bytes = 128;   // 32 channels of 32 bits

    Writer() = default;
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;

    // A new file at path (an existing one is replaced), recording in format (its data_offset and data_bytes are
    // ignored). ENAGA_FILE_OK, an ENAGA_FILE_* error, or not_wav for a format parse() would not read back or wider
    // than max_frame_bytes.
    int32_t create(const char *path, const Format &format, void *ring, uint32_t ring_bytes) {
        close();
        pcm_ = enaga_pcm_format(format.encoding, format.bits);
        if (pcm_ < 0 || format.channels == 0 || format.frame_bytes() > max_frame_bytes) return not_wav;
        format_ = format;
        format_.data_offset = header_bytes;
        format_.data_bytes = 0;
        frames_ = 0;
        lost_ = 0;
        tail_bytes_ = 0;
        return stream_.create(path, header_bytes, ring, ring_bytes);
    }

    // frames frames of format().channels interleaved floats (±1 full scale): those taken, the rest lost.
    uint32_t write(const float *in, uint32_t frames) {
        const uint32_t channels = format_.channels, frame = format_.frame_bytes();
        const uint32_t per_chunk = sizeof chunk_ / frame;
        uint32_t taken = 0;
        if (!stream_.is_open() || !finish_tail()) { lost_ += frames; return 0; }
        while (taken < frames) {
            uint32_t n = frames - taken < per_chunk ? frames - taken : per_chunk;
            enaga_float_to_pcm(in + taken * channels, chunk_, pcm_, int(n * channels));
            uint32_t moved = put(n * frame);
            taken += moved;
            if (moved < n || tail_bytes_) break;     // the ring is full
        }
        frames_ += taken;
        lost_ += frames - taken;
        return taken;
    }

    // Bytes already in the file's format, whole frames: the frames taken.
    uint32_t write_bytes(const void *data, uint32_t bytes) {
        const uint32_t frame = format_.frame_bytes(), frames = stream_.is_open() ? bytes / frame : 0;
        const uint8_t *p = static_cast<const uint8_t *>(data);
        uint32_t taken = 0;
        if (!frames || !finish_tail()) { lost_ += frames; return 0; }
        while (taken < frames) {
            uint32_t n = frames - taken < sizeof chunk_ / frame ? frames - taken : sizeof chunk_ / frame;
            for (uint32_t i = 0; i < n * frame; i++) chunk_[i] = p[taken * frame + i];
            uint32_t moved = put(n * frame);
            taken += moved;
            if (moved < n || tail_bytes_) break;     // the ring is full
        }
        frames_ += taken;
        lost_ += frames - taken;
        return taken;
    }

    // Writes out what is left, the header with the final size over the file's start, and closes. Main context;
    // waits for the card. ENAGA_FILE_OK (also when nothing is open) or an error. When the card filled during the
    // recording, the file still gets its header, counting what reached the card, and close() says
    // ENAGA_FILE_FULL.
    int32_t close() {
        if (!stream_.is_open()) return ENAGA_FILE_OK;
        if (!finish_tail()) {                // the ring still full (the card busy): that frame stays cut short,
            frames_ = frames_ - 1;           // its start the file's last bytes, outside the header's count
            lost_ = lost_ + 1;
            tail_bytes_ = 0;
        }
        uint8_t head[header_bytes];
        files::Stream::Status s = stream_.status();
        uint32_t bytes = s.state < 0 ? s.position - s.buffered : s.position;   // failed: the rest never went
        header(head, format_, bytes - bytes % format_.frame_bytes());   // a frame cut short is not counted
        return stream_.close(head, header_bytes);
    }

    bool is_open() const { return stream_.is_open(); }
    const Format &format() const { return format_; }
    uint32_t frames() const { return frames_; }            // frames written so far
    uint32_t frames_lost() const { return lost_; }         // frames dropped: the ring was full, or nothing open
    // The stream's state (main context): state (a negative error once the card failed or filled), position
    // (bytes of samples so far), buffered (bytes in the ring), underruns.
    files::Stream::Status status() const { return stream_.status(); }

private:
    // n bytes of chunk_ to the stream: the whole frames moved. A frame the ring took only part of is counted as
    // moved; its other bytes wait in tail_ and go first next time, so the file stays whole frames.
    uint32_t put(uint32_t n) {
        const uint32_t frame = format_.frame_bytes();
        uint32_t got = stream_.write(chunk_, n), part = got % frame;
        if (part) {
            tail_bytes_ = frame - part;
            for (uint32_t i = 0; i < tail_bytes_; i++) tail_[i] = chunk_[got + i];
        }
        return got / frame + (part ? 1u : 0u);
    }
    bool finish_tail() {                                   // true once no frame is cut short
        if (!tail_bytes_) return true;
        uint32_t got = stream_.write(tail_, tail_bytes_);
        for (uint32_t i = got; i < tail_bytes_; i++) tail_[i - got] = tail_[i];
        tail_bytes_ -= got;
        return tail_bytes_ == 0;
    }

    files::Stream stream_;
    Format format_;
    int pcm_ = -1;
    volatile uint32_t frames_ = 0, lost_ = 0;
    uint32_t tail_bytes_ = 0;
    uint8_t tail_[max_frame_bytes] = {};
    uint8_t chunk_[768] = {};                              // 64 frames of 24-bit stereo, 6 of 32 x 32-bit
};


// Reads a WAV file into a dsp::Sample in the background, a chunk at a time between the app's callbacks, so the
// screen and controls stay live: any format parse() knows, as float, mono or stereo (a file with more channels
// gives its first two), converted to the output rate on the way (enaga::dsp's resampler) unless asked not to.
// Main context. The Loader must outlive its load, as a member of the app does (requests pending when stop()
// returns are dropped without their callbacks).
//
//     enaga::wav::Loader loader_;
//     enaga::dsp::Sample kick_;
//     loader_.load<&App::loaded>("/SAMPLES/Kick.wav", kick_, this);
//     void loaded(int32_t result) { if (result > 0) ...kick_ holds `result` frames }
class Loader {
public:
    static constexpr uint32_t chunk_bytes = 16384;  // read and converted per step (a few ms of the main loop)
    static constexpr uint32_t min_sample_rate = 8000, max_sample_rate = 192000;   // in Hz: the files it takes (others: not_wav)

    Loader() = default;
    Loader(const Loader &) = delete;
    Loader &operator=(const Loader &) = delete;
    ~Loader() { free_buffers(); }

    // How load() keeps the sample, combined with |: the default converts to the output rate, as float.
    enum Options : uint32_t {
        keep_rate = 1,              // the file's rate, not converted (play it with Sample::rate_for)
        as_int16 = 2,               // the frames as int16 (Sample::allocate), half the memory of float
    };
    friend constexpr Options operator|(Options a, Options b) { return Options(uint32_t(a) | uint32_t(b)); }

    // Starts loading path into sample (its old frames released at once). done(int32_t result) runs later in the
    // main context: the frames loaded, or a negative error (ENAGA_FILE_*, not_wav, no_memory), the sample then
    // empty. Returns ENAGA_FILE_OK, or an error at once (ENAGA_FILE_BUSY while a load is under way), with no
    // callback.
    template <auto Done, class T>
    int32_t load(const char *path, dsp::Sample &sample, T *object, Options options = Options(0)) {
        return start(path, sample, &files::detail::done<T, Done>, object, !(options & keep_rate), options & as_int16);
    }
    int32_t load(const char *path, dsp::Sample &sample, enaga_file_done_t done, void *user,
                 Options options = Options(0)) {
        return start(path, sample, done, user, !(options & keep_rate), options & as_int16);
    }

    // As load, but only `frames` frames from frame `first` on, counted at the file's own rate (fewer if the file
    // ends first): part of a file too long for memory. A first frame at or past the file's end, or 0 frames, ends
    // bad_region.
    // A converted region starts as a file does (the resampler's window has nothing before it).
    template <auto Done, class T>
    int32_t load_region(const char *path, uint32_t first, uint32_t frames, dsp::Sample &sample, T *object,
                        Options options = Options(0)) {
        return start(path, sample, &files::detail::done<T, Done>, object, !(options & keep_rate), options & as_int16,
                     first, frames);
    }
    int32_t load_region(const char *path, uint32_t first, uint32_t frames, dsp::Sample &sample,
                        enaga_file_done_t done, void *user, Options options = Options(0)) {
        return start(path, sample, done, user, !(options & keep_rate), options & as_int16, first, frames);
    }

    // The last file's format and length in frames at its own rate, once its header is read (from its callback
    // on, also after an error past the header; 0 frames before).
    const Format &format() const { return format_; }
    uint32_t file_frames() const { return file_frames_; }

    // Stops a load: no callback. The Loader stays busy until the file service hands back its buffer (the next
    // main-loop pass or so).
    void cancel() {
        if (state_ == reading || state_ == reading_header) {
            file_.close();                              // the pending read ends ENAGA_FILE_CANCELLED
            state_ = cancelling;
            if (sample_) sample_->release();
        }
    }
    bool busy() const { return state_ != idle; }
    // How far: 0 to 1, by the bytes read.
    float progress() const {
        return data_total_ ? float(data_total_ - data_left_) * enaga_reciprocal(float(data_total_)) : 0.0f;
    }

private:
    enum State : uint8_t { idle, reading_header, reading, cancelling };
    static constexpr uint32_t header_max = 1u << 20;   // how far into a file the sample data may start
    static constexpr int block = 256;                  // frames converted at a time

    int32_t start(const char *path, dsp::Sample &sample, enaga_file_done_t done, void *user, bool to_output_rate,
                  bool int16, uint32_t first = 0, uint32_t count = 0xFFFFFFFFu) {
        if (state_ != idle) return ENAGA_FILE_BUSY;
        sample.release();
        int32_t r = file_.open(path, ENAGA_FILE_READ);
        if (r < 0) return r;
        int32_t size = file_.size();
        if (size < 0) {
            file_.close();
            return size;
        }
        buffer_bytes_ = uint32_t(size) < chunk_bytes ? uint32_t(size) : chunk_bytes;
        buffer_ = new (std::nothrow) uint8_t[buffer_bytes_ ? buffer_bytes_ : 1];
        if (!buffer_) {
            file_.close();
            return no_memory;
        }
        sample_ = &sample;
        done_ = done;
        user_ = user;
        to_output_rate_ = to_output_rate;
        int16_ = int16;
        first_ = first;
        count_ = count;
        file_size_ = uint32_t(size);
        file_frames_ = 0;
        data_total_ = data_left_ = 0;
        written_ = carry_ = 0;
        state_ = reading_header;
        r = file_.read<&Loader::header_read>(buffer_, buffer_bytes_, this);
        if (r < 0) {
            file_.close();
            free_buffers();
            state_ = idle;
            return r;
        }
        return ENAGA_FILE_OK;
    }

    void header_read(int32_t result) {
        if (state_ == cancelling) return finish_cancel();
        if (result < 0) return finish(result);
        uint32_t got = uint32_t(result);
        format_ = Format();
        bool parsed = parse(buffer_, got, format_);
        if (!parsed && got == buffer_bytes_ && file_size_ > got && buffer_bytes_ < header_max && got >= 12 &&
            detail::tag(buffer_, "RIFF") && detail::tag(buffer_ + 8, "WAVE")) {
            // The data starts further in (large chunks before it): read up to header_max from the start again.
            delete[] buffer_;
            buffer_bytes_ = file_size_ < header_max ? file_size_ : header_max;
            buffer_ = new (std::nothrow) uint8_t[buffer_bytes_];
            if (!buffer_) return finish(no_memory);
            if (file_.seek(0) < 0) return finish(ENAGA_FILE_CARD_ERROR);
            int32_t r = file_.read<&Loader::header_read>(buffer_, buffer_bytes_, this);
            if (r < 0) return finish(r);
            return;
        }
        if (!parsed || !format_.frame_bytes() || format_.frame_bytes() > sizeof carry_bytes_ ||
            format_.rate < min_sample_rate || format_.rate > max_sample_rate || format_.data_offset > got)
            return finish(not_wav);
        uint32_t available = file_size_ - format_.data_offset;
        data_total_ = format_.data_bytes && format_.data_bytes < available ? format_.data_bytes : available;
        uint32_t fb = format_.frame_bytes();
        uint32_t frames = data_total_ / fb;
        file_frames_ = frames;
        if (!frames) return finish(not_wav);
        if (first_ >= frames) return finish(bad_region);
        frames -= first_;
        if (count_ < frames) frames = count_;
        if (!frames) return finish(bad_region);
        data_total_ = data_left_ = frames * fb;
        uint32_t from = format_.data_offset + first_ * fb;     // where the region's bytes start in the file
        channels_ = format_.channels < 2 ? 1 : 2;
        pcm_ = enaga_pcm_format(format_.encoding, format_.bits);
        resample_ = to_output_rate_ && format_.rate != uint32_t(ENAGA_SAMPLE_RATE);
        uint32_t rate = resample_ ? uint32_t(ENAGA_SAMPLE_RATE) : format_.rate;
        uint32_t room = resample_ ? uint32_t(uint64_t(frames) * ENAGA_SAMPLE_RATE / format_.rate) + 2 : frames;
        if (resample_) {
            table_ = new (std::nothrow) float[enaga_resample_table_size()];
            if (!table_) return finish(no_memory);
            enaga_resample_table(table_, format_.rate, ENAGA_SAMPLE_RATE);
            for (uint32_t c = 0; c < channels_; c++) enaga_resampler_init(&resampler_[c], table_, format_.rate, ENAGA_SAMPLE_RATE);
        }
        if (!sample_->allocate(room, channels_, rate, int16_)) return finish(no_memory);
        state_ = reading;
        if (from < got) consume(buffer_ + from, got - from);
        else if (file_.seek(from) < 0) return finish(ENAGA_FILE_CARD_ERROR);
        next();
    }

    void chunk_read(int32_t result) {
        if (state_ == cancelling) return finish_cancel();
        if (result < 0) return finish(result);
        consume(buffer_, uint32_t(result));
        if (result == 0 && data_left_) data_left_ = 0;     // the file ended early: keep what came
        next();
    }

    // Reads the next chunk, or ends the load when the data is all in.
    void next() {
        if (!data_left_) return complete();
        if (buffer_bytes_ > chunk_bytes) {                 // after a long header: back to the chunk size
            delete[] buffer_;
            buffer_bytes_ = chunk_bytes;
            buffer_ = new (std::nothrow) uint8_t[buffer_bytes_];
            if (!buffer_) return finish(no_memory);
        }
        uint32_t want = data_left_ < buffer_bytes_ ? data_left_ : buffer_bytes_;
        int32_t r = file_.read<&Loader::chunk_read>(buffer_, want, this);
        if (r < 0) finish(r);
    }

    // Converts the bytes of sample data at p (frames split across chunks wait in carry_bytes_).
    void consume(const uint8_t *p, uint32_t bytes) {
        uint32_t fb = format_.frame_bytes();
        bytes = bytes < data_left_ ? bytes : data_left_;
        data_left_ -= bytes;
        if (carry_) {                                      // complete the frame split by the last chunk
            uint32_t need = fb - carry_, take = need < bytes ? need : bytes;
            for (uint32_t i = 0; i < take; i++) carry_bytes_[carry_ + i] = p[i];
            carry_ += take;
            p += take;
            bytes -= take;
            if (carry_ < fb) return;
            convert(carry_bytes_, 1);
            carry_ = 0;
        }
        uint32_t frames = bytes / fb;
        for (uint32_t done = 0; done < frames;) {
            uint32_t n = frames - done < uint32_t(block) ? frames - done : uint32_t(block);
            convert(p + done * fb, n);
            done += n;
        }
        for (uint32_t i = frames * fb; i < bytes; i++) carry_bytes_[carry_++] = p[i];
    }

    // n whole frames at p, to float, through the resampler if converting, into the sample.
    void convert(const uint8_t *p, uint32_t n) {
        float in[block];
        uint32_t step = format_.bits / 8u;
        for (uint32_t c = 0; c < channels_; c++) {
            enaga_pcm_to_float(p + c * step, pcm_, format_.channels, in, int(n));
            write(c, in, int(n), c + 1 == channels_);
        }
    }

    // Channel c's n inputs to the sample (last: the final channel of these inputs, which moves the write position).
    void write(uint32_t c, const float *in, int n, bool last) {
        float *out = sample_->data();
        int16_t *out16 = sample_->data16();
        uint32_t room = sample_->frames(), at = written_;
        auto put = [&](uint32_t i, float v) {
            if (out16) out16[i] = to_int16(v);
            else out[i] = v;
        };
        if (!resample_) {
            for (int i = 0; i < n && at < room; i++, at++) put(at * channels_ + c, in[i]);
        } else {
            float made_out[2 * block];
            for (int used = 0;;) {                         // until a call leaves room: all inputs taken
                int taken = 0, made = enaga_resample(&resampler_[c], in + used, n - used, made_out, 2 * block, &taken);
                for (int i = 0; i < made && at < room; i++, at++) put(at * channels_ + c, made_out[i]);
                used += taken;
                if (made < 2 * block) break;
            }
        }
        if (last) written_ = at;
    }

    void complete() {
        if (resample_) {                                   // the last outputs need TAPS / 2 inputs after them
            float zeros[ENAGA_RESAMPLE_TAPS / 2] = {};
            uint32_t start = written_;
            for (uint32_t c = 0; c < channels_; c++) {
                written_ = start;
                write(c, zeros, ENAGA_RESAMPLE_TAPS / 2, true);
            }
        }
        sample_->set_frames(written_);
        finish(int32_t(written_));
    }

    void finish(int32_t result) {
        file_.close();
        free_buffers();
        if (result < 0 && sample_) sample_->release();
        state_ = idle;
        enaga_file_done_t done = done_;
        void *user = user_;
        sample_ = nullptr;
        if (done) done(user, result);                      // may start another load
    }
    void finish_cancel() {
        free_buffers();
        sample_ = nullptr;
        state_ = idle;
    }
    void free_buffers() {
        delete[] buffer_;
        delete[] table_;
        buffer_ = nullptr;
        table_ = nullptr;
    }

    files::File file_;
    State state_ = idle;
    dsp::Sample *sample_ = nullptr;
    enaga_file_done_t done_ = nullptr;
    void *user_ = nullptr;
    bool to_output_rate_ = true, resample_ = false, int16_ = false;

    static int16_t to_int16(float x) {             // as enaga_float_to_int16: clamped, rounded
        int16_t v;
        enaga_float_to_int16(&x, &v, 1);
        return v;
    }
    uint8_t *buffer_ = nullptr;
    uint32_t buffer_bytes_ = 0, file_size_ = 0;
    Format format_;
    int pcm_ = 0;
    uint32_t channels_ = 1, data_total_ = 0, data_left_ = 0, written_ = 0, carry_ = 0;
    uint32_t first_ = 0, count_ = 0, file_frames_ = 0;
    uint8_t carry_bytes_[64] = {};                         // a frame split across chunks (64 bytes at most)
    float *table_ = nullptr;
    enaga_resampler resampler_[2] = {};
};

// Plays a WAV file of any length (up to a WAV's 4 GiB, past files::size()'s 2 GiB) from the card in audio(), at any rate and pitch, through a stream: for a long
// backing track, a song, a field recording. Any format parse() knows (a file with more than two channels plays its
// first two). The rate conversion is SamplePlayer's (4-point cubic interpolation, run on the frames as they come),
// so a stereo file costs about as much as one SamplePlayer voice plus the format conversion.
//
//     enaga::wav::StreamPlayer song_;
//     song_.open("/SAMPLES/Song.wav", ring_, 1 << 18);          // main context; ring_ from the heap
//     ...in audio(): song_.render_add(left, right, frames, song_.rate_for(0.0f), 0.8f, 0.8f);
//
// open() reads the header in the background and then opens the stream; playback starts at the first render after
// the ring has filled: until then render gives silence and reads nothing, so the start never stutters. The same
// after seek(). ready() (main context) says whether the next render plays. Size the ring for the card's slowest moments,
// as for Writer (256 KiB holds 1.4 s of 16-bit stereo at 48 kHz).
//
// If the ring runs dry (the card too slow), the player waits where it is: the rest of the block is silent,
// underruns() counts it, and the file goes on from the same frame when data comes, so nothing is skipped. A rate
// above max_speed is taken as max_speed. Main context for open, ready, state, seek and close; audio for render and
// render_add (one context: not both at once). The player must outlive its open, as a member of the app does.
class StreamPlayer {
public:
    static constexpr float max_speed = 4.0f;         // source frames per output frame (2 octaves up at 48 kHz)
    enum State : int32_t { closed = 0, opening, filling, playing, ended };   // or a negative error

    StreamPlayer() = default;
    StreamPlayer(const StreamPlayer &) = delete;
    StreamPlayer &operator=(const StreamPlayer &) = delete;
    ~StreamPlayer() { close(); }

    // Starts opening path: ENAGA_FILE_OK, then the header is read in the background and the stream opened (state()
    // goes opening, filling, then playing once the ring has filled); or an error at once. The ring (a power of two, at least
    // ENAGA_STREAM_RING_MIN) belongs to Enaga until close(). state() is negative if the file proves not a WAV
    // (not_wav, also for a rate outside Loader's) or can't be streamed.
    int32_t open(const char *path, void *ring, uint32_t ring_bytes) {
        close();
        if (state_ == cancelling) return ENAGA_FILE_BUSY;
        uint32_t i = 0;
        for (; path[i] && i < ENAGA_FILE_PATH_MAX; i++) path_[i] = path[i];
        if (path[i]) return ENAGA_FILE_BAD_PATH;
        path_[i] = 0;
        int32_t r = file_.open(path, ENAGA_FILE_READ);
        if (r < 0) return r;
        int32_t size = file_.size();
        if (size < 0) {
            file_.close();
            return size;
        }
        file_size_ = uint32_t(size);
        ring_ = ring;
        ring_bytes_ = ring_bytes;
        return read_header(file_size_ < Loader::chunk_bytes ? file_size_ : Loader::chunk_bytes);
    }

    // Main context: true once the ring has filled after open() or seek(), and from then on: the next render plays.
    // A question only; render starts playback by itself whether or not it is asked.
    bool ready() const {
        return state_ == playing || state_ == ended || (state_ == filling && (armed_ || (waiting_ && streams_[cur_].ready())));
    }

    // Main context: closed, opening, filling, playing, ended (played to its end), or a negative error (the open's,
    // or the stream's: the card went or failed).
    int32_t state() {
        if (state_ == filling && armed_) state_ = playing;
        if (state_ == playing && finished_) state_ = ended;
        if (state_ == filling || state_ == playing)
            for (files::Stream &st : streams_)
                if (st.is_open() && st.status().state < 0) return st.status().state;
        return state_ == cancelling ? int32_t(closed) : int32_t(state_);
    }

    // Main context: plays from frame `frame` of the file (past the end: at the end; with a loop set, at or past its
    // end: at its start), once the ring has filled again; silent until then. ENAGA_FILE_OK, ENAGA_FILE_BAD_HANDLE
    // before the header is read, or the stream's error.
    int32_t seek(uint32_t frame) {
        if (state_ != filling && state_ != playing && state_ != ended) return ENAGA_FILE_BAD_HANDLE;
        disarm();
        apply_loop();                                      // a loop() audio hadn't taken up yet
        const uint32_t fb = format_.frame_bytes(), frames = data_total_ / fb;
        start_frame_ = frame < frames ? frame : frames;
        if (loop_on_ && start_frame_ >= loop_end_) start_frame_ = loop_start_;
        finished_ = 0;
        position_ = start_frame_;
        const uint32_t offset = format_.data_offset + start_frame_ * fb;
        const int cur = cur_;
        files::Stream &now = streams_[cur];
        int32_t r = now.seek(offset);                      // at once; the card moves in the background
        if (r < 0) r = now.open(path_, offset, ring_for(cur), ring_bytes_for(cur));   // it failed: opened again
        if (r >= 0 && loop_on_) spare_to(loop_start_);
        state_ = r < 0 ? State(r) : filling;
        if (r >= 0) wait_for_ring();
        return r;
    }

    // Loop regions (Enaga 1.1). Main context: from now on, playing that reaches frame `end` (past the file's end: its
    // end) goes on from frame `start`, without a gap: frames before `start` play once, then [start, end) over and
    // over (playing already past `end` goes to `start` at once). A second stream, on `ring` (a power of two, at
    // least ENAGA_STREAM_RING_MIN; Enaga's until close()), waits at `start` meanwhile: at the loop's end audio()
    // carries on from it, and sends the first back to `start` for the next time round. So the loop must last longer
    // than a ring takes to fill again (a seek: 7 ms on a unit, about 20 among eight streams), or its start comes
    // late, as a dry ring does; keep short loops in memory (SamplePlayer). Called again (with the same ring, or
    // nullptr, from the second call on) it moves the loop, taken up by the next render. ENAGA_FILE_OK;
    // ENAGA_FILE_BAD_HANDLE before the header is read; bad_loop for fewer than loop_min frames; the stream's
    // error. One of the app's 16 streams more.
    static constexpr uint32_t loop_min = 512;
    int32_t loop(uint32_t start, uint32_t end, void *ring, uint32_t ring_bytes) {
        if (state_ != filling && state_ != playing && state_ != ended) return ENAGA_FILE_BAD_HANDLE;
        const uint32_t frames = data_total_ / format_.frame_bytes();
        if (end > frames) end = frames;
        if (start >= end || end - start < loop_min) return bad_loop;
        if (!streams_[1 - cur_].is_open()) {               // the first loop: cur_ can't change until it is taken up
            if (!ring) return ENAGA_FILE_BAD_HANDLE;
            ring2_ = ring;
            ring2_bytes_ = ring_bytes;
            const int spare = 1 - cur_;
            int32_t r = streams_[spare].open(path_, format_.data_offset + start * format_.frame_bytes(),
                                             ring_for(spare), ring_bytes_for(spare));
            if (r < 0) return r;
            spare_at_ = start;
        }
        ask_start_ = start;
        ask_end_ = end;
        ask_on_ = 1;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        asked_ = asked_ + 1;                               // last: audio takes up the three above
        return ENAGA_FILE_OK;
    }
    // Main context: no loop from the next render; playing goes on to the file's end. The second stream stays open
    // (and its ring Enaga's) until close().
    void unloop() {
        ask_on_ = 0;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        asked_ = asked_ + 1;
    }
    // The loop as taken up: whether one is set, and its frames.
    bool looping() const { return loop_on_ != 0; }
    uint32_t loop_start() const { return loop_start_; }
    uint32_t loop_end() const { return loop_end_; }

    // Main context: stops and closes; the ring is the app's again (unless the header was still being read: then
    // when that read is cancelled, in the main loop).
    void close() {
        disarm();
        for (files::Stream &st : streams_) st.close();
        cur_ = 0;
        loop_on_ = 0;
        taken_ = asked_;
        ring2_ = nullptr;
        if (state_ == opening) {                           // the header read has the buffer until its callback
            file_.close();
            state_ = cancelling;
            return;
        }
        if (state_ != cancelling) state_ = closed;
    }

    // Audio context: up to n frames, advancing `rate` source frames per output frame (rate_for), into left and
    // right as SamplePlayer::render does (a mono file into left only); silence where there is nothing to play
    // (before the ring first fills, a dry ring, after the end). The frames played.
    int render(float *left, float *right, int n, float rate) { return run(left, right, n, rate, false, 0, 0); }
    // The same, added into left and right (a mono file into both) with gains gliding from the last call's.
    int render_add(float *left, float *right, int n, float rate, float gain_l, float gain_r) {
        return run(left, right, n, rate, true, gain_l, gain_r);
    }

    // The rate that plays the file `semitones` up at out_rate (0: as recorded).
    float rate_for(float semitones, float out_rate = 48000.0f) const {
        return enaga_semitones(semitones) * float(format_.rate) * enaga_reciprocal(out_rate);
    }
    // Any context, once the header is read (state filling or later).
    const Format &format() const { return format_; }
    uint32_t frames() const { return format_.frame_bytes() ? data_total_ / format_.frame_bytes() : 0; }
    // Frames of the file played so far (counted from its start, seek included), and blocks a dry ring cut short.
    uint32_t position() const { return position_; }
    uint32_t underruns() const { return underruns_; }
    // Audio context too: true once the file has played to its end.
    bool finished() const { return finished_ != 0; }

private:
    enum : int32_t { cancelling = 5 };
    static constexpr int block = 64;                                   // frames rendered per step
    static constexpr int window = int(block * max_speed) + 8;           // frames held: a step's taps and history
    static constexpr uint32_t stage_bytes = 2048;                      // read from the ring per step
    static constexpr uint32_t frame_max = 64;                          // bytes of the widest frame taken
    static constexpr uint32_t multi = 64;                              // frames a step, more than 2 channels

    int32_t read_header(uint32_t bytes) {
        header_ = new (std::nothrow) uint8_t[bytes ? bytes : 1];
        if (!header_) {
            file_.close();
            return no_memory;
        }
        header_bytes_ = bytes;
        state_ = opening;
        int32_t r = file_.read<&StreamPlayer::header_read>(header_, bytes, this);
        if (r < 0) {
            file_.close();
            free_header();
            state_ = closed;
        }
        return r < 0 ? r : int32_t(ENAGA_FILE_OK);
    }

    void header_read(int32_t result) {
        if (state_ == cancelling) {
            free_header();
            state_ = closed;
            return;
        }
        if (result < 0) return fail(result);
        uint32_t got = uint32_t(result);
        format_ = Format();
        bool parsed = parse(header_, got, format_);
        if (!parsed && got == header_bytes_ && file_size_ > got && header_bytes_ < (1u << 20) && got >= 12 &&
            detail::tag(header_, "RIFF") && detail::tag(header_ + 8, "WAVE")) {
            free_header();                                 // the data starts further in: read up to 1 MiB
            if (file_.seek(0) < 0) return fail(ENAGA_FILE_CARD_ERROR);
            int32_t r = read_header(file_size_ < (1u << 20) ? file_size_ : (1u << 20));
            if (r < 0) fail(r);
            return;
        }
        free_header();
        file_.close();
        const uint32_t fb = format_.frame_bytes();
        if (!parsed || !fb || fb > frame_max || format_.rate < Loader::min_sample_rate || format_.rate > Loader::max_sample_rate ||
            format_.data_offset >= file_size_)
            return fail(not_wav);
        uint32_t available = file_size_ - format_.data_offset;
        if (file_size_ == 0x7FFFFFFFu && format_.data_bytes > available)   // files::size() stops at 2 GiB: past
            available = format_.data_bytes;                                 // it, the header's size is taken
        data_total_ = format_.data_bytes && format_.data_bytes < available ? format_.data_bytes : available;
        data_total_ -= data_total_ % fb;
        if (!data_total_) return fail(not_wav);
        pcm_ = enaga_pcm_format(format_.encoding, format_.bits);
        channels_ = format_.channels < 2 ? 1 : 2;
        start_frame_ = 0;
        const int cur = cur_;
        int32_t r = streams_[cur].open(path_, format_.data_offset, ring_for(cur), ring_bytes_for(cur));
        if (r < 0) return fail(r);
        state_ = filling;
        wait_for_ring();
    }

    void fail(int32_t error) {
        file_.close();
        free_header();
        state_ = State(error);
    }
    void free_header() {
        delete[] header_;
        header_ = nullptr;
    }

    void disarm() {
        waiting_ = 0;
        armed_ = 0;                                        // audio stops touching the window before we do
        std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    // The window reset, then audio starts playing at the first render that finds the ring filled.
    void wait_for_ring() {
        restart();
        std::atomic_signal_fence(std::memory_order_seq_cst);   // the window is reset before audio sees waiting_
        waiting_ = 1;
    }

    // The window back to the start: one frame of silence before the first (the interpolation's history).
    void restart() {
        for (int i = 0; i < 2 * 2; i++) window_[i] = 0.0f;
        have_ = 1;
        end_ = 0;
        carry_ = 0;
        read_at_ = start_frame_ * format_.frame_bytes();
        limit();
        wrap_at_ = -1;
        padded_ = 0;
        finished_ = left_ == 0;
        position_ = start_frame_;
        sample_ = {window_, 1, channels_, format_.rate, nullptr};
        enaga_sample_player_start(&player_, &sample_, 0, 0, 0);
        player_.position = int64_t(1) << 32;
    }

    // Fills the window to `want` frames from the ring, as far as it has them; at the file's end, two frames of
    // silence after the last (its taps), once.
    void fill(int want) {
        const uint32_t fb = format_.frame_bytes(), step = format_.bits / 8u;
        while (have_ < want) {
            if (!left_) {
                if (!loop_on_ || wrap_at_ >= 0) break;    // the file's end; or the last time round not yet played
                wrap_at_ = have_;                          // the loop's start comes next, from the other stream
                wrap_to_ = loop_start_;
                const int32_t was = cur_;
                cur_ = 1 - was;
                send(was, loop_start_);                    // the next time round, on the one just used
                read_at_ = loop_start_ * fb;
                limit();
                if (!left_) break;
            }
            uint32_t room = uint32_t(want - have_) * fb - carry_;
            if (room > stage_bytes - carry_) room = (stage_bytes - carry_) / fb * fb;
            if (room > left_) room = left_;
            if (format_.channels > 2 && room > multi * fb) room = multi * fb;
            uint32_t got = streams_[cur_].read(stage_ + carry_, room);
            left_ -= got;
            read_at_ += got;
            uint32_t bytes = carry_ + got, frames = bytes / fb;
            float *to = window_ + have_ * int(channels_);
            if (format_.channels <= 2) {
                enaga_pcm_to_float(stage_, pcm_, 1, to, int(frames * channels_));
            } else {                                       // more channels: the first two, interleaved
                float l[multi], r[multi];
                enaga_pcm_to_float(stage_, pcm_, format_.channels, l, int(frames));
                enaga_pcm_to_float(stage_ + step, pcm_, format_.channels, r, int(frames));
                for (uint32_t i = 0; i < frames; i++) { to[2 * i] = l[i]; to[2 * i + 1] = r[i]; }
            }
            have_ += int(frames);
            carry_ = bytes - frames * fb;                  // a frame split by the ring waits for its other bytes
            for (uint32_t i = 0; i < carry_; i++) stage_[i] = stage_[frames * fb + i];
            if (got < room) break;                         // the ring has no more for now
        }
        if (!left_ && !padded_ && !loop_on_) {
            end_ = have_;
            for (int i = 0; i < 2 * int(channels_); i++) window_[have_ * int(channels_) + i] = 0.0f;
            have_ += 2;
            padded_ = 1;
        }
    }

    int run(float *left, float *right, int n, float rate, bool add, float gain_l, float gain_r) {
        int made = 0;
        if (!armed_ && waiting_ && streams_[cur_].ready()) {
            waiting_ = 0;
            armed_ = 1;
        }
        if (armed_) apply_loop();
        if (!armed_) {
            if (!add) clear(left, right, 0, n);
            return 0;
        }
        rate = enaga_clamp(rate, 0.0f, max_speed);
        for (int done = 0; done < n;) {
            int count = n - done < block ? n - done : block;
            int k = step(left + done, right ? right + done : nullptr, count, rate, add, gain_l, gain_r);
            if (!add) clear(left + done, right ? right + done : nullptr, k, count);
            made += k;
            done += count;
            if (k < count) {
                if (!finished_) underruns_ = underruns_ + 1;
                break;
            }
        }
        if (!add && made < n) clear(left, right, made, n);
        return made;
    }

    // One step of up to `block` frames: the frames played (fewer if the ring ran dry or the file ended).
    int step(float *left, float *right, int n, float rate, bool add, float gain_l, float gain_r) {
        if (finished_) return 0;
        const uint32_t whole = uint32_t(rate);
        const int64_t step = int64_t(whole) << 32 | int64_t(uint32_t((rate - float(whole)) * 2147483648.0f) << 1);
        fill(int(((player_.position + int64_t(n) * step) >> 32) + 3));
        // The frames whose taps the window holds: positions below `limit` (and below the file's end, if in).
        int limit = have_ - 2;
        if (padded_ && end_ < limit) limit = end_;
        int64_t room = (int64_t(limit) << 32) - player_.position;
        int k = 0;
        if (room > 0) {
            if (step == 0) k = n;
            else {
                double fit = double(room) / double(step);  // frames i with position + i step < limit
                k = fit >= double(n) ? n : int(fit);
                if (k < n && player_.position + int64_t(k) * step < (int64_t(limit) << 32)) k++;
            }
        }
        if (k > 0) {
            sample_.frames = uint32_t(have_);
            player_.end = uint32_t(have_);
            player_.active = 1;
            if (add) enaga_sample_player_render_add(&player_, left, right, k, rate, gain_l, gain_r);
            else enaga_sample_player_render(&player_, left, right, k, rate);
        }
        // Drop the frames behind the position, keeping one before it.
        int x = int(player_.position >> 32), drop = x - 1;
        if (drop > 0) {
            const int c = int(channels_);
            for (int i = 0; i < (have_ - drop) * c; i++) window_[i] = window_[i + drop * c];
            have_ -= drop;
            if (padded_) end_ -= drop;
            player_.position -= int64_t(drop) << 32;
            if (wrap_at_ >= 0 && 1 + drop >= wrap_at_) {   // played into the loop's start again
                position_ = wrap_to_ + uint32_t(1 + drop - wrap_at_);
                wrap_at_ = -1;
            } else {
                position_ = position_ + uint32_t(drop);
                if (wrap_at_ >= 0) wrap_at_ -= drop;
            }
        }
        if (padded_ && player_.position >= (int64_t(end_) << 32)) finished_ = 1;
        return k;
    }

    // The bytes the current stream may still give: to the loop's end, or the file's.
    void limit() {
        const uint32_t fb = format_.frame_bytes(), stop = loop_on_ ? loop_end_ * fb : data_total_;
        left_ = read_at_ < stop ? stop - read_at_ : 0;
    }
    void *ring_for(int32_t i) const { return i == 0 ? ring_ : ring2_; }   // stream 0 on open()'s ring
    uint32_t ring_bytes_for(int32_t i) const { return i == 0 ? ring_bytes_ : ring2_bytes_; }
    void send(int32_t i, uint32_t frame) {                 // a stream to `frame` (any context; Stream::seek)
        streams_[i].seek(format_.data_offset + frame * format_.frame_bytes());
    }
    void spare_to(uint32_t frame) {
        if (spare_at_ != frame || !streams_[1 - cur_].is_open()) send(1 - cur_, frame);
        spare_at_ = frame;
    }
    // A loop() or unloop() not yet taken up (audio, while playing; the main context, with audio stopped).
    void apply_loop() {
        const uint32_t asked = asked_;
        if (asked == taken_) return;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        loop_on_ = ask_on_ && streams_[1 - cur_].is_open();
        if (loop_on_) {
            loop_start_ = ask_start_;
            loop_end_ = ask_end_;
            spare_to(loop_start_);                         // the one not played from (not read until the switch)
        }
        taken_ = asked;
        limit();
    }

    void clear(float *left, float *right, int from, int to) {
        for (int i = from; i < to; i++) left[i] = 0.0f;
        if (right && channels_ == 2)
            for (int i = from; i < to; i++) right[i] = 0.0f;
    }

    files::File file_;
    files::Stream streams_[2];                         // playing, and the loop's (from the first loop())
    char path_[ENAGA_FILE_PATH_MAX + 1] = {};
    void *ring_ = nullptr, *ring2_ = nullptr;
    uint32_t ring_bytes_ = 0, ring2_bytes_ = 0;
    uint8_t *header_ = nullptr;
    uint32_t header_bytes_ = 0, file_size_ = 0;
    int32_t state_ = closed;
    Format format_;
    int pcm_ = 0;
    uint32_t channels_ = 1, data_total_ = 0, start_frame_ = 0;

    // Audio context's while armed_ (main context's only while not).
    volatile int32_t armed_ = 0, finished_ = 0, waiting_ = 0;   // waiting_: main sets it, audio clears it on arming
    volatile uint32_t position_ = 0, underruns_ = 0;
    volatile int32_t cur_ = 0;                         // the stream played from
    volatile uint32_t ask_start_ = 0, ask_end_ = 0, ask_on_ = 0, asked_ = 0, taken_ = 0;   // loop(), for audio
    volatile uint32_t loop_on_ = 0, loop_start_ = 0, loop_end_ = 0, spare_at_ = 0;
    uint32_t left_ = 0, carry_ = 0, read_at_ = 0;      // bytes the stream may still give; of a split frame; read so far
    int wrap_at_ = -1;                                 // where in the window the loop's start begins, while there
    uint32_t wrap_to_ = 0;
    int have_ = 0, end_ = 0, padded_ = 0;              // frames in the window; where the file's last one ends
    enaga_sample sample_{};
    enaga_sample_player player_{};
    float window_[2 * window] = {};
    uint8_t stage_[stage_bytes + frame_max] = {};
};

}  // namespace enaga::wav
