"""tools/host_test.py, the PC tests for app developers: an app folder's tests built with its sources, the DSP
library and the stand-in host table, and run. A passing test, a failing one, a crash and one that does not compile
each give the status and report they should; the stand-in host's log, MIDI, clock, placed ticks, in-memory
card and USB Outs work; and the sampler
example's own tests pass (with the sanitizers too). Needs only the PC's g++ and gcc.

    python3 -B -m unittest tests.test_host_test
"""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
TOOL = ENAGA / "tools" / "host_test.py"

APP = """#include <enaga/app.hpp>
int twice(int x) { return 2 * x; }
class A : public enaga::App {};
ENAGA_APP(A)
"""

PASSING = """#include <enaga/testing.hpp>
#include <enaga/clock.hpp>
#include <enaga/midi.hpp>
using namespace enaga::testing;
int twice(int x);
int main() {
    Checks t;
    t.check("the app's code is linked in", twice(21) == 42);
    t.near("a sine's frequency", frequency(sine(440, frames(0.5))), 440, 0.01);
    t.near("its RMS", rms(sine(100, frames(1.0))), 0.70710678, 1e-4);
    t.check("an impulse arrives", first_above(impulse(100, 37), 0.5) == 37);
    Buffer stereo = render(1000, [](float *l, float *r, int n) { for (int i = 0; i < n; i++) { l[i] = 1; r[i] = -1; } });
    t.check("render gives interleaved stereo", stereo.size() == 2000 && channel(stereo, 1)[999] == -1.0f);
    t.check("a WAV out", write_wav(output("out.wav"), stereo));
    Buffer back;
    int channels = 0;
    uint32_t sample_rate = 0;
    t.check("and back", read_wav(output("out.wav"), back, channels, sample_rate) && channels == 2);
    t.same("the same samples", back, stereo);
    t.check("an input file", read_wav(input("in.wav"), back, channels, sample_rate) && sample_rate == 22050);
    enaga::log("HELLO");
    t.check("a MIDI send succeeds", enaga::midi::note_on(2, 60, 100));
    t.check("the log", logged().size() == 1 && logged()[0] == "HELLO");
    t.check("the MIDI", midi_sent().size() == 1 && midi_sent()[0][0] == 0x92);
    run_clock(120);
    enaga::clock::Tick ticks[8];
    uint32_t count = 0;
    for (int block = 0; block < 750; block++) count += enaga::clock::ticks(ticks, 8);
    t.check("192 ticks a second at 120 BPM", count == 192);
    t.check("the app stops the clock", enaga::clock::stop() && !enaga::clock::running());
    t.check("sets its tempo", enaga::clock::set_tempo(60) && enaga::clock::tempo() == 60 && !enaga::clock::set_tempo(400));
    t.check("and starts it from 0", enaga::clock::start() && enaga::clock::running() && enaga::clock::position() == 0);
    count = 0;
    for (int block = 0; block < 750; block++) count += enaga::clock::ticks(ticks, 8);
    t.check("96 ticks a second at 60 BPM", count == 96);
    return t.finish();
}
"""

FAILING = """#include <enaga/testing.hpp>
int main() {
    enaga::testing::Checks t;
    t.near("one is two", 1, 2, 0.5);
    t.check("true", true);
    return t.finish();
}
"""

CRASHING = """#include <enaga/testing.hpp>
#include <cstdio>
int main() {
    std::printf("BEFORE THE CRASH\\n");
    volatile int *p = nullptr;
    return *p;
}
"""

CARD = """#include <enaga/testing.hpp>
#include <enaga/clock.hpp>
#include <enaga/files.hpp>
#include <enaga/wav.hpp>
#include <cstring>
using namespace enaga::testing;
namespace files = enaga::files;

struct Loaded {
    int32_t result = 1;
    void done(int32_t r) { result = r; }
};

int main() {
    Checks t;
    char buffer[64] = {};
    t.check("no card at first", files::read_all("/SAMPLES/A.TXT", buffer, sizeof buffer) == ENAGA_FILE_NO_CARD);
    card_file("/SAMPLES/Kick.txt", {'k', 'i', 'c', 'k'});
    t.check("a file put on the card reads back, any case",
            files::read_all("/samples/KICK.TXT", buffer, sizeof buffer) == 4 && std::memcmp(buffer, "kick", 4) == 0);
    t.check("saves in the data folder", files::save("/ENAGA/DATA/TEST/P.BIN", "abc", 3) == ENAGA_FILE_OK);
    t.check("which the test reads", card_contents("/ENAGA/DATA/TEST/P.BIN") == std::vector<uint8_t>({'a', 'b', 'c'}));
    t.check("not outside its areas", files::save("/ENAGA/APPS/X.BIN", "abc", 3) == ENAGA_FILE_DENIED);
    t.check("a bad path", files::save("/SAMPLES/../X", "a", 1) == ENAGA_FILE_BAD_PATH);
    files::Info info;
    t.check("info", files::info("/SAMPLES/KICK.TXT", info) == ENAGA_FILE_OK && info.size == 4
            && std::strcmp(info.name, "Kick.txt") == 0);

    card_file("/RECORD/Old/Deep/a.txt", {'a'});
    t.check("a file renamed", files::rename("/RECORD/old/deep/A.TXT", "/RECORD/new/b.txt") == ENAGA_FILE_OK
            && card_contents("/RECORD/new/b.txt") == std::vector<uint8_t>({'a'})
            && files::info("/RECORD/Old/Deep/a.txt", info) == ENAGA_FILE_NOT_FOUND);
    t.check("a folder renamed", files::rename("/RECORD/new", "/RECORD/Old/Moved") == ENAGA_FILE_OK
            && files::read_all("/RECORD/Old/Moved/b.txt", buffer, sizeof buffer) == 1
            && files::info("/RECORD/new", info) == ENAGA_FILE_NOT_FOUND);
    t.check("not over another", files::rename("/RECORD/Old/Moved/b.txt", "/SAMPLES/Kick.txt") == ENAGA_FILE_EXISTS);
    t.check("nor into itself", files::rename("/RECORD/Old", "/RECORD/old/x") == ENAGA_FILE_BAD_PATH);
    t.check("nor from nothing", files::rename("/SAMPLES/None", "/SAMPLES/x") == ENAGA_FILE_NOT_FOUND);

    Loaded loaded;
    t.check("a load is queued", files::load<&Loaded::done>("/SAMPLES/KICK.TXT", buffer, sizeof buffer, &loaded) == 0);
    t.check("and waits", loaded.result == 1 && pending_files() == 1);
    t.check("until the test runs it", run_files() == 1 && loaded.result == 4);

    // A WAV through wav::Loader: its requests run as the test pumps them.
    std::vector<uint8_t> wav = {'R','I','F','F', 44,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
                                0x80,0xBB,0,0, 0,0x77,1,0, 2,0, 16,0, 'd','a','t','a', 8,0,0,0, 0,0x40, 0,0xC0, 0,0, 0,0};
    card_file("/SAMPLES/S.WAV", wav);
    enaga::wav::Loader loader;
    enaga::dsp::Sample sample;
    t.check("a WAV load starts", loader.load<&Loaded::done>("/SAMPLES/S.WAV", sample, &loaded) == ENAGA_FILE_OK);
    while (pending_files()) run_files(1);
    t.check("and ends with its frames", loaded.result == 4 && sample.frames() == 4 && sample.data()[0] == 0.5f
            && sample.data()[1] == -0.5f);
    t.check("a region of it", loader.load_region<&Loaded::done>("/SAMPLES/S.WAV", 1, 2, sample, &loaded) == ENAGA_FILE_OK);
    while (pending_files()) run_files(1);
    t.check("is just those frames", loaded.result == 2 && sample.frames() == 2 && sample.data()[0] == -0.5f
            && sample.data()[1] == 0.0f && loader.file_frames() == 4 && loader.format().bits == 16);
    loader.load_region<&Loaded::done>("/SAMPLES/S.WAV", 4, 1, sample, &loaded);
    while (pending_files()) run_files(1);
    t.check("none past the end", loaded.result == enaga::wav::bad_region && sample.frames() == 0);

    // Listing.
    struct Lister {
        std::vector<std::string> names;
        int32_t result = 0;
        void entry(const files::Info &i) { names.push_back(i.name); }
        void done(int32_t r) { result = r; }
    } lister;
    files::list<&Lister::entry, &Lister::done>("/SAMPLES", &lister);
    run_files();
    t.check("a list", lister.result == 2 && lister.names.size() == 2);

    // A recording stream, then playing it back.
    std::vector<uint8_t> ring(4096);
    files::Stream rec;
    t.check("a recording opens", rec.create("/RECORD/TAKE.RAW", 4, ring.data(), 4096) >= 0);
    t.check("takes bytes", rec.write("12345678", 8) == 8);
    t.check("closes with its header", rec.close("HEAD", 4) == ENAGA_FILE_OK);
    t.check("which is on the card", card_contents("/RECORD/TAKE.RAW")
            == std::vector<uint8_t>({'H','E','A','D','1','2','3','4','5','6','7','8'}));
    files::Stream play;
    t.check("plays from an offset", play.open("/RECORD/TAKE.RAW", 4, ring.data(), 4096) >= 0 && play.ready());
    starve_streams(true);
    t.check("a starved stream gives nothing", play.read(buffer, 4) == 0 && play.status().underruns == 1);
    starve_streams(false);
    t.check("then the bytes", play.read(buffer, 8) == 8 && std::memcmp(buffer, "12345678", 8) == 0);
    t.check("and ends", play.status().state == ENAGA_STREAM_ENDED);
    play.close();

    // Failures.
    fail_card(ENAGA_FILE_CARD_ERROR);
    t.check("a failing card", files::read_all("/SAMPLES/KICK.TXT", buffer, sizeof buffer) == ENAGA_FILE_CARD_ERROR);
    fail_card(0);
    files::File f("/SAMPLES/KICK.TXT", ENAGA_FILE_READ);
    Loaded read;
    f.read<&Loaded::done>(buffer, 4, &read);
    f.close();
    run_files();
    t.check("a read on a closed handle is cancelled", read.result == ENAGA_FILE_CANCELLED);
    // Its handle reused while the cancelled read still waits: that read's end is not the new file's (the review of
    // 2026-12-17: it took the new file's pending read away, then counted below zero).
    files::File g("/SAMPLES/KICK.TXT", ENAGA_FILE_READ);
    Loaded old, fresh;
    g.read<&Loaded::done>(buffer, 4, &old);
    g.close();
    files::File h("/SAMPLES/KICK.TXT", ENAGA_FILE_READ);
    h.read<&Loaded::done>(buffer, 4, &fresh);
    run_files(1);
    t.check("the cancelled read ends", old.result == ENAGA_FILE_CANCELLED && fresh.result == 1);
    t.check("and the new one's still pending", h.seek(0) == ENAGA_FILE_BUSY);
    run_files(1);
    t.check("until it ends", fresh.result == 4 && h.seek(0) == ENAGA_FILE_OK);
    h.close();
    remove_card();
    t.check("a removed card", files::read_all("/SAMPLES/KICK.TXT", buffer, sizeof buffer) == ENAGA_FILE_NO_CARD);
    insert_card();
    t.check("put back, its files are there", files::read_all("/SAMPLES/KICK.TXT", buffer, sizeof buffer) == 4);

    // The card's space: 32 GiB less its files, a KiB each at least; a size and a free space the test sets; counting.
    uint32_t free_kib = 0, total_kib = 0;
    t.check("space", files::space(free_kib, total_kib) == ENAGA_FILE_OK && total_kib == 32u << 20 &&
                         free_kib < total_kib && free_kib > total_kib - 64);
    const uint32_t before = free_kib;
    files::save("/RECORD/BIG.BIN", std::vector<uint8_t>(10000).data(), 10000);
    t.check("a file takes its KiB", files::space(free_kib, total_kib) == ENAGA_FILE_OK && free_kib == before - 10);
    card_size(1000);
    card_free(5);
    t.check("as the test says", files::space(free_kib, total_kib) == ENAGA_FILE_OK && free_kib == 5 && total_kib == 1000);
    card_free(-1);
    fail_card(ENAGA_FILE_FULL);
    t.check("a full card", files::space(free_kib, total_kib) == ENAGA_FILE_OK && free_kib == 0);
    fail_card(0);
    card_counting(true);
    t.check("still counting", files::space(free_kib, total_kib) == ENAGA_FILE_BUSY);
    card_counting(false);
    card_size(32u << 20);
    remove_card();
    t.check("no card, no space", files::space(free_kib, total_kib) == ENAGA_FILE_NO_CARD);
    insert_card();

    // A tick placed on a frame.
    place_tick(7, 33);
    enaga::clock::Tick ticks[4];
    t.check("a placed tick", enaga::clock::ticks(ticks, 4) == 1 && ticks[0].tick == 7 && ticks[0].frame == 33);
    return t.finish();
}
"""

USB = """#include <enaga/testing.hpp>
#include <enaga/app.hpp>
using namespace enaga::testing;

// A block's worth of a track sent to its Out, as a Multitrack app's audio() would.
void block(int n, bool twice_to_out_1) {
    float one[2 * ENAGA_BLOCK_FRAMES], two[2 * ENAGA_BLOCK_FRAMES];
    for (int i = 0; i < 2 * n; i++) { one[i] = 0.25f; two[i] = i % 2 ? -0.5f : 0.5f; }
    if (enaga::usb::outputs()) {
        enaga::usb::send(1, one, uint32_t(n));
        if (twice_to_out_1) enaga::usb::send(1, one, uint32_t(n));
        enaga::usb::send(2, two, uint32_t(n));
        enaga::usb::send(9, two, uint32_t(n));    // no Out 9: ignored
    }
}

int main() {
    Checks t;
    t.check("no computer records at first", enaga::usb::outputs() == 0);
    block(64, false);
    end_usb_block();
    t.check("so nothing is kept", usb_sent(1).empty() && usb_sent(2).empty());
    set_usb_outputs(ENAGA_USB_OUTPUTS);
    t.check("then one records Multitrack", enaga::usb::outputs() == ENAGA_USB_OUTPUTS);
    block(64, true);
    t.check("the block under way is there", usb_sent(1).size() == 128 && usb_sent(1)[0] == 0.5f);
    t.check("an Out not sent to has nothing yet", usb_sent(3).empty());
    end_usb_block();
    t.check("sends to one Out in a block add up", usb_sent(1).size() == 128 && usb_sent(1)[127] == 0.5f);
    t.check("interleaved stereo", usb_sent(2)[0] == 0.5f && usb_sent(2)[1] == -0.5f);
    t.check("an Out not sent to is silent", usb_sent(3).size() == 128 && peak(usb_sent(3)) == 0);
    t.check("no Out 0 or 9", usb_sent(0).empty() && usb_sent(9).empty());
    Buffer main = render(100, [](float *l, float *, int n) { block(n, false); for (int i = 0; i < n; i++) l[i] = 1; });
    t.check("render ends each block: the Outs line up with what it returns",
            usb_sent(1).size() == 128 + 200 && usb_sent(2).size() == 128 + 200 && usb_sent(8).size() == 128 + 200);
    t.check("a second block's sends start afresh", usb_sent(1)[128] == 0.25f && usb_sent(1).back() == 0.25f);
    t.check("a short send is padded with silence", [] { block(10, false); end_usb_block(); return true; }()
            && usb_sent(2).size() == 328 + 128 && usb_sent(2)[328 + 19] == -0.5f && usb_sent(2)[328 + 20] == 0);
    clear_host();
    t.check("clear_host forgets them", usb_sent(1).empty() && enaga::usb::outputs() == ENAGA_USB_OUTPUTS);
    set_usb_outputs(0);
    block(64, false);
    end_usb_block();
    t.check("and with nobody recording, sends are dropped again", usb_sent(1).empty());
    return t.finish();
}
"""


def wav_22050():
    import struct
    data = bytes(400)
    fmt = struct.pack("<HHIIHH", 1, 1, 22050, 44100, 2, 16)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data
    return b"RIFF" + struct.pack("<I", len(body)) + body


@unittest.skipUnless(shutil.which("g++") and shutil.which("gcc"), "needs the PC's g++ and gcc")
class HostTest(unittest.TestCase):
    def run_tool(self, app, *args):
        return subprocess.run([sys.executable, "-B", str(TOOL), str(app), *args], capture_output=True, text=True)

    def make_app(self, d, **tests):
        app = Path(d) / "app"
        (app / "tests").mkdir(parents=True)
        (app / "app.cpp").write_text(APP)
        (app / "tests" / "in.wav").write_bytes(wav_22050())
        for name, source in tests.items():
            (app / "tests" / f"{name}.cpp").write_text(source)
        return app

    def test_passing_failing_and_crashing_tests(self):
        with tempfile.TemporaryDirectory() as d:
            app = self.make_app(d, passing=PASSING, failing=FAILING, crashing=CRASHING)
            r = self.run_tool(app)
            self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
            self.assertIn("ok: 17 checks", r.stdout)
            self.assertIn("FAIL one is two: got 1, want 2 (within 0.5)", r.stdout)
            self.assertIn("1 of 2 checks failed", r.stdout)
            self.assertIn("BEFORE THE CRASH", r.stdout)           # printed before the crash, not lost
            self.assertIn("crashing crashed (SIGSEGV)", r.stdout)
            self.assertIn("1 of 3 passed; failed: crashing, failing", r.stdout)
            self.assertTrue((app / "build" / "host-test" / "out.wav").is_file())
            r = self.run_tool(app, "passing")                     # one test by name
            self.assertEqual((r.returncode, r.stdout.count("== ")), (0, 1), r.stdout + r.stderr)
            r = self.run_tool(app, "passing", "pasing")           # a mistyped name, beside a right one
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn("no test named pasing", r.stderr)

    def test_a_test_that_does_not_compile(self):
        with tempfile.TemporaryDirectory() as d:
            app = self.make_app(d, broken="int main() { return undefined_thing; }\n")
            r = self.run_tool(app)
            self.assertEqual(r.returncode, 2)
            self.assertIn("undefined_thing", r.stderr)
            self.assertIn("host_test: g++ failed", r.stderr)

    def test_no_tests(self):
        with tempfile.TemporaryDirectory() as d:
            app = self.make_app(d)
            r = self.run_tool(app)
            self.assertEqual(r.returncode, 2)
            self.assertIn("no tests in", r.stderr)

    def test_the_card_in_memory_and_placed_ticks(self):
        with tempfile.TemporaryDirectory() as d:
            app = self.make_app(d, card=CARD)
            for args in ([], ["--sanitize"]):
                with self.subTest(args=args):
                    r = self.run_tool(app, *args)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn("1 of 1 passed", r.stdout)

    def test_usb_outputs(self):
        with tempfile.TemporaryDirectory() as d:
            app = self.make_app(d, usb=USB)
            for args in ([], ["--sanitize"]):
                with self.subTest(args=args):
                    r = self.run_tool(app, *args)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                    self.assertIn("ok: 14 checks", r.stdout)

    def test_the_sampler_examples_tests(self):
        for args in ([], ["--sanitize"]):
            with self.subTest(args=args):
                r = self.run_tool(ENAGA / "examples" / "sampler", *args)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("1 of 1 passed", r.stdout)


if __name__ == "__main__":
    unittest.main()
