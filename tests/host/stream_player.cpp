// wav::StreamPlayer on the stand-in host (tests/test_stream_player.py): a file played at its own rate gives its
// samples exactly; at other rates the same samples as SamplePlayer over the whole file in memory, whatever the
// window's shifts; a dry ring waits and goes on from the same frame; seek; the end; mono into both; errors.
#include <enaga/testing.hpp>
#include <enaga/wav.hpp>

#include <cstring>

using namespace enaga::testing;
namespace wav = enaga::wav;
namespace dsp = enaga::dsp;

static uint8_t ring[1 << 14];

// A WAV of `frames` frames: 16-bit, a different value in each sample (a sine and a slower one, so interpolation
// is checked against something smooth), and a LIST chunk after the data, which must not be played.
static std::vector<uint8_t> make_wav(uint32_t frames, uint16_t channels, uint32_t rate, uint16_t bits, Buffer &as_float) {
    wav::Format f;
    f.channels = channels;
    f.rate = rate;
    f.bits = bits;
    const uint32_t bytes = frames * f.frame_bytes();
    std::vector<uint8_t> file(44 + bytes);
    wav::header(file.data(), f, bytes);
    as_float.assign(size_t(frames) * channels, 0.0f);
    const int pcm = enaga_pcm_format(f.encoding, bits);
    for (uint32_t i = 0; i < frames; i++)
        for (uint32_t c = 0; c < channels; c++) {
            float v = 0.7f * float(std::sin(0.05 * double(i) * (c + 1) + c));
            enaga_float_to_pcm(&v, file.data() + 44 + (size_t(i) * channels + c) * (bits / 8), pcm, 1);
        }
    enaga_pcm_to_float(file.data() + 44, pcm, 1, as_float.data(), int(as_float.size()));
    const uint8_t list[] = {'L', 'I', 'S', 'T', 4, 0, 0, 0, 'J', 'U', 'N', 'K'};
    file.insert(file.end(), list, list + sizeof list);
    return file;
}

// Plays n frames in blocks of 64 through render(): stereo interleaved out.
static Buffer play(wav::StreamPlayer &p, size_t frames, float rate, int *made = nullptr) {
    int total = 0;
    Buffer out = render(frames, [&](float *l, float *r, int n) { total += p.render(l, r, n, rate); });
    if (made) *made = total;
    return out;
}

static bool open_and_fill(wav::StreamPlayer &p, const char *path) {
    if (p.open(path, ring, sizeof ring) != ENAGA_FILE_OK) return false;
    if (p.state() != wav::StreamPlayer::opening || p.ready()) return false;
    run_files();
    return p.state() == wav::StreamPlayer::filling && p.ready() && p.state() == wav::StreamPlayer::playing;
}

int main() {
    Checks t;
    Buffer source;
    card_file("/SAMPLES/A.WAV", make_wav(3000, 2, 48000, 16, source));

    wav::StreamPlayer p;
    t.check("a missing file", p.open("/SAMPLES/NONE.WAV", ring, sizeof ring) == ENAGA_FILE_NOT_FOUND);
    t.check("before ready(), silence and nothing read",
            p.open("/SAMPLES/A.WAV", ring, sizeof ring) == ENAGA_FILE_OK && peak(play(p, 64, 1.0f)) == 0);
    run_files();
    t.check("the header read", p.state() == wav::StreamPlayer::filling && p.frames() == 3000 && p.format().rate == 48000);
    t.check("still silent until ready()", peak(play(p, 64, 1.0f)) == 0 && p.position() == 0);
    t.check("ready() starts it", p.ready() && p.state() == wav::StreamPlayer::playing);

    // At its own rate: the file's samples exactly, and nothing after the data chunk.
    int made = 0;
    Buffer out = play(p, 3100, 1.0f, &made);
    t.same("its own rate gives its samples", slice(out, 0, 6000), source);
    t.check("then silence", peak(slice(out, 6000, out.size())) == 0 && made == 3000);
    t.check("the end", p.finished() && p.state() == wav::StreamPlayer::ended && p.position() == 3000);
    t.check("no underruns", p.underruns() == 0);

    // Other rates: as SamplePlayer over the whole file, but for the frames whose taps reach before the first frame
    // (silence here, the first frame repeated there) or after the last (likewise): within 1 / rate and 2 / rate of
    // the ends.
    dsp::Sample whole;
    whole.allocate(3000, 2, 48000);
    std::memcpy(whole.data(), source.data(), source.size() * 4);
    for (float rate : {0.37f, 0.5f, 1.0f, 1.0884354f, 2.0f, 3.9f}) {
        dsp::SamplePlayer ref;
        ref.start(whole);
        Buffer want = render(size_t(3000 / rate) + 64, [&](float *l, float *r, int n) { ref.render(l, r, n, rate); });
        t.check("seek to the start", p.seek(0) == ENAGA_FILE_OK && !p.finished() && p.ready());
        Buffer got = play(p, size_t(3000 / rate) + 64, rate, &made);
        size_t from = 2 * size_t(std::ceil(1.0 / rate)), to = 2 * (size_t(made) - size_t(std::ceil(2.0 / rate)) - 1);
        t.near("frames made at that rate", double(made), std::ceil(3000.0 / rate), 1);
        t.same("the same samples as SamplePlayer", slice(got, from, to), slice(want, from, to));
    }
    t.check("a rate above max_rate is max_rate", p.seek(0) == 0 && p.ready() && (play(p, 64, 9.0f), p.position() == 256));

    // A dry ring: the block cut short, counted, and the file goes on from the same frame.
    t.check("seek", p.seek(1000) == ENAGA_FILE_OK && p.ready() && p.position() == 1000);
    Buffer a = play(p, 100, 1.0f);
    starve_streams(true);
    Buffer dry = play(p, 200, 1.0f, &made);
    starve_streams(false);
    Buffer b = play(p, 100, 1.0f);
    t.check("a dry ring: what the window held, then silence, counted", made < 64 && p.underruns() > 0);
    Buffer joined = slice(a, 0, a.size());
    for (size_t i = 0; i < size_t(2 * made); i++) joined.push_back(dry[i]);
    joined.insert(joined.end(), b.begin(), b.end());
    t.same("nothing skipped", joined, slice(source, 2000, 2000 + joined.size()));
    t.check("seek past the end: at the end", p.seek(5000) == 0 && p.ready() && p.finished());

    // Mono, 24-bit: render into left alone; render_add into both, with its gains.
    Buffer mono;
    card_file("/SAMPLES/M.WAV", make_wav(500, 1, 44100, 24, mono));
    wav::StreamPlayer m;
    t.check("a mono file", open_and_fill(m, "/SAMPLES/M.WAV") && m.format().channels == 1);
    float left[64], right[64];
    t.check("render: left only", m.render(left, nullptr, 64, 1.0f) == 64 && left[10] == mono[10]);
    for (int i = 0; i < 64; i++) left[i] = right[i] = 1.0f;
    m.render_add(left, right, 64, 1.0f, 0.5f, 0.25f);
    t.check("render_add: into both", left[3] == 1.0f + 0.5f * mono[67] && right[3] == 1.0f + 0.25f * mono[67]);
    t.near("rate_for", m.rate_for(12.0f), 2 * 44100.0 / 48000.0, 1e-5);

    // More than two channels: the first two.
    Buffer four;
    card_file("/SAMPLES/F.WAV", make_wav(300, 4, 48000, 16, four));
    wav::StreamPlayer q;
    t.check("a 4-channel file", open_and_fill(q, "/SAMPLES/F.WAV"));
    Buffer first_two;
    for (size_t i = 0; i < 300; i++) { first_two.push_back(four[4 * i]); first_two.push_back(four[4 * i + 1]); }
    t.same("plays its first two", slice(play(q, 300, 1.0f), 0, 600), first_two);

    // Errors.
    card_file("/SAMPLES/X.WAV", {'n', 'o', 't', ' ', 'a', ' ', 'w', 'a', 'v', 'e', ' ', 'f', 'i', 'l', 'e'});
    wav::StreamPlayer x;
    t.check("not a WAV", x.open("/SAMPLES/X.WAV", ring, sizeof ring) == 0 && run_files() == 1 && x.state() == wav::not_wav);
    t.check("a bad ring", x.open("/SAMPLES/A.WAV", ring, 5000) == 0 && run_files() == 1 && x.state() == ENAGA_FILE_TOO_BIG);
    wav::StreamPlayer y;
    t.check("closed while opening", y.open("/SAMPLES/A.WAV", ring, sizeof ring) == 0 && (y.close(), run_files() == 1)
            && y.state() == wav::StreamPlayer::closed && !y.ready());
    t.check("then opens again", open_and_fill(y, "/SAMPLES/A.WAV"));
    fail_card(ENAGA_FILE_CARD_ERROR);
    t.check("a card error shows in state()", y.state() == ENAGA_FILE_CARD_ERROR);
    fail_card(0);
    return t.finish();
}
