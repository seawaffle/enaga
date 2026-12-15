"""Background copies (enaga::copy, firmware/kernel/copy.c) on the emulator, each case a small app made here: copies of
awkward sizes and alignments arrive whole with the bytes around them untouched, the refusals (overlap, outside the
app's memory, from audio(), a full queue), queued copies finishing in order while the audio runs on, copy_done from
audio(), and an app dropped with copies waiting leaving the next app a working service.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_copy
"""
import struct
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))

import build_app  # noqa: E402
import paths  # noqa: E402

MS = 372_000
BOOT = 300_000_000
CLR = 30
HEAD = """#include <enaga/app.hpp>
#include <enaga/string.h>
extern "C" { volatile uint32_t g_ok, g_bad, g_result[16], g_done_in_audio, g_step; }
[[maybe_unused]] static uint8_t *g_src, *g_dst;
[[maybe_unused]] static void fill(uint8_t *p, uint32_t n, uint32_t seed) { for (uint32_t i = 0; i < n; i++) p[i] = uint8_t((i * 2654435761u + seed) >> 13); }
"""


def build(key, code):
    folder = paths.BUILD / "copy" / key
    folder.mkdir(parents=True, exist_ok=True)
    source = folder / "app.cpp"
    if not source.exists() or source.read_text() != HEAD + code:
        source.write_text(HEAD + code)
    built = build_app.build(folder, folder / "out", key.upper())
    return built["package"], build_app.symbols(built["elf"])


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Copy(unittest.TestCase):
    def emulate(self, apps, ms=0):
        from emulate import Emulation
        files = {}
        self.sym = {}
        for key, code in apps.items():
            package, sym = build(key, code)
            self.sym.setdefault("first", sym)
            self.sym[key] = sym
            folder = paths.BUILD / "copy" / key / "out"
            (folder / "APP.ENA").write_bytes(package)
            files[f"/ENAGA/APPS/{key.upper()}/APP.ENA"] = folder / "APP.ENA"
        self.emu = Emulation(card_files=files)
        self.addCleanup(self.emu.close)
        self.run_ms(BOOT // MS + ms)
        return self.emu

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def start(self, folder):                           # as the menu would; then CLR closes the menu over it
        self.emu.cpu.write(self.emu.names["apps_next"], folder + b"\0")
        self.run_ms(100)
        for down in (True, False):
            self.emu.key(CLR, down)
            self.run_ms(30)
        self.run_ms(400)

    def value(self, name, key="first", index=0):
        return struct.unpack("<I", self.emu.cpu.read(self.sym[key][name] + 4 * index, 4))[0]

    def test_copies_arrive_whole_and_touch_nothing_else(self):
        # Each case: source and destination offsets from 128-byte-aligned buffers, and a size. Guard bytes on both
        # sides of the destination must keep their pattern; the destination must equal the source.
        emu = self.emulate({"whole": """
struct Case { uint32_t src_off, dst_off, bytes; };
static const Case kCases[] = {
    {0, 0, 0}, {3, 5, 1}, {1, 7, 100}, {0, 0, 128}, {0, 64, 200}, {0, 0, 16384}, {5, 0, 16384 + 128},
    {7, 33, 3 * 16384 + 5000}, {0, 0, 1 << 20}, {9, 101, (1 << 20) + 77}, {0, 0, 256}, {64, 0, 300},
};
constexpr uint32_t kGuard = 512;
class T : public enaga::App {
    bool init() override {
        g_src = static_cast<uint8_t *>(operator new(2u << 20)) ;
        g_dst = static_cast<uint8_t *>(operator new((2u << 20) + 2 * kGuard));
        g_src = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(g_src) + 127) & ~uintptr_t(127));
        g_dst = reinterpret_cast<uint8_t *>((reinterpret_cast<uintptr_t>(g_dst) + kGuard + 127) & ~uintptr_t(127));
        return true;
    }
    void update(uint32_t) override {
        if (g_step >= sizeof kCases / sizeof kCases[0]) return;
        const Case &c = kCases[g_step];
        uint8_t *src = g_src + c.src_off, *dst = g_dst + c.dst_off;
        fill(src, c.bytes, g_step + 1);
        fill(dst - kGuard, c.bytes + 2 * kGuard, 0xA5);     // the old contents, guards included, in the cache
        int copy = enaga::copy::start(dst, src, c.bytes);
        if (copy < 0) { g_bad = g_bad + 1; g_step = g_step + 1; return; }
        while (!enaga::copy::done(copy)) {}
        uint8_t expect[kGuard];
        bool good = memcmp(dst, src, c.bytes) == 0;
        fill(expect, kGuard, 0xA5);
        good = good && memcmp(dst - kGuard, expect, kGuard) == 0;
        uint8_t after[kGuard];                               // the pattern carried on past the copy
        for (uint32_t i = 0; i < kGuard; i++) after[i] = uint8_t(((c.bytes + kGuard + i) * 2654435761u + 0xA5) >> 13);
        good = good && memcmp(dst + c.bytes, after, kGuard) == 0;
        if (good) g_ok = g_ok + 1; else { g_bad = g_bad + 1; g_result[0] = g_step; }
        g_step = g_step + 1;
    }
    void audio(const float *, float *out, uint32_t frames) override { for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0; }
};
ENAGA_APP(T)
"""}, ms=500)
        report = emu.report()
        self.assertEqual(report["app_status"], "APP RUNNING", report["log"])
        self.assertEqual((self.value("g_ok"), self.value("g_bad")), (12, 0), f"first bad case {self.value('g_result')}")
        self.assertEqual(report["audio_overruns"], 0)
        # TC1 below TC0 and the DSP on the system bus (MSTPRI1 bits 12-14; unit session 32); TC0's field untouched
        mstpri1 = struct.unpack("<I", emu.cpu.read(0x01C14114, 4))[0]
        self.assertEqual((mstpri1 >> 12 & 7, mstpri1 >> 8 & 7), (4, 0))

    def test_refusals_and_a_queue_in_order(self):
        # g_result: 0 overlap, 1 kernel memory, 2 beyond the app's memory, 3 from audio(); 4-12 nine 4 MiB copies
        # started at once (the last -2 when the queue holds eight); 13 1 once all eight are done, in order.
        emu = self.emulate({"queue": """
constexpr uint32_t kBig = 4u << 20;
static int copies[9];
static volatile int g_audio_tried;
class T : public enaga::App {
    bool init() override {
        g_src = static_cast<uint8_t *>(operator new(kBig));
        g_dst = static_cast<uint8_t *>(operator new(8 * kBig));
        fill(g_src, kBig, 7);
        g_result[0] = uint32_t(enaga::copy::start(g_src + 100, g_src, 1000));
        g_result[1] = uint32_t(enaga::copy::start(g_dst, reinterpret_cast<const void *>(0xC0001000u), 1000));
        g_result[2] = uint32_t(enaga::copy::start(reinterpret_cast<void *>(0xC7FFFF00u), g_src, 1000));
        for (int i = 0; i < 9; i++) copies[i] = enaga::copy::start(g_dst + (i % 8) * kBig, g_src, kBig);
        for (int i = 0; i < 9; i++) g_result[4 + i] = uint32_t(copies[i]);
        return true;
    }
    void update(uint32_t) override {
        if (g_result[13]) return;
        for (int i = 0; i < 8; i++) {
            if (!enaga::copy::done(copies[i])) return;
        }
        bool good = true;
        for (int i = 0; i < 8; i++) good = good && memcmp(g_dst + i * kBig, g_src, kBig) == 0;
        g_result[13] = good ? 1 : 2;
    }
    void audio(const float *, float *out, uint32_t frames) override {
        if (!g_audio_tried) { g_audio_tried = 1; g_result[3] = uint32_t(enaga::copy::start(g_dst, g_src, 64)); }
        if (enaga::copy::done(copies[7])) g_done_in_audio = 1;
        for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0;
    }
};
ENAGA_APP(T)
"""}, ms=1500)
        report = emu.report()
        self.assertEqual(report["app_status"], "APP RUNNING", report["log"])
        result = [self.value("g_result", index=i) for i in range(14)]
        self.assertEqual(result[0:4], [0xFFFFFFFF] * 4)
        self.assertEqual(result[4:12], list(range(result[4], result[4] + 8)))
        # -2: eight already waiting. An emulator without EDMA transfer durations (before smpltrek-re c27c402, as CI's
        # pin) completes each copy as it starts, so the queue never fills there and the ninth is the next number.
        self.assertIn(result[12], (0xFFFFFFFE, result[4] + 8))
        self.assertEqual(result[13], 1)
        self.assertEqual(self.value("g_done_in_audio"), 1)
        self.assertEqual(report["audio_overruns"], 0)

    def test_an_app_dropped_mid_copy_leaves_the_service_working(self):
        # DROP queues eight 4 MiB copies and fails at its first update(): the kernel drops what waits and lets the one
        # in flight end. AFTER, started next, copies and checks. Both are started by name, as the menu would.
        emu = self.emulate({"drop": """
class T : public enaga::App {
    bool init() override {
        g_src = static_cast<uint8_t *>(operator new(4u << 20));
        g_dst = static_cast<uint8_t *>(operator new(32u << 20));
        for (int i = 0; i < 8; i++) enaga::copy::start(g_dst + i * (4u << 20), g_src, 4u << 20);
        return true;
    }
    void update(uint32_t) override { enaga::fatal("DROPPED"); }
};
ENAGA_APP(T)
""", "after": """
class T : public enaga::App {
    void update(uint32_t) override {
        if (g_step) return;
        g_step = 1;
        static uint8_t a[100000], b[100000];
        fill(a, sizeof a, 3);
        int copy = enaga::copy::start(b, a, sizeof a);
        while (copy >= 0 && !enaga::copy::done(copy)) {}
        g_ok = copy >= 0 && memcmp(a, b, sizeof a) == 0;
    }
};
ENAGA_APP(T)
"""})
        self.start(b"DROP")
        self.assertEqual(emu.text("crash_reason", 48), "DROPPED")
        self.start(b"AFTER")
        report = emu.report()
        self.assertNotIn("COPY STUCK", report["log"])
        self.assertEqual(report["app_status"], "APP RUNNING", report["log"])
        self.assertEqual(self.value("g_ok", "after"), 1)


if __name__ == "__main__":
    unittest.main()
