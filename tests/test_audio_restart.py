"""McASP0's transmitter stops at its first underrun, and Enaga restarts it (firmware/kernel/audio.c, audio_check). An app
here makes the underrun as unit sessions 28 and 29 did: 1 MiB by EDMA as chained 4 KiB transfers on queue 0, the
audio's own transfer controller. The app starts them on F1. The blocks must go on afterwards, with one restart, and the
app's left and right words must reach the codec one after the other again. Which slot each lands in can't be checked
here: the emulator's capture numbers slots by counting words, while its transmitter starts again at slot 0 on the
frame grid. On a unit the codec's frame sync sets slot 0, as at power-on. Needs an emulator that models the stop
(smpltrek-re 6ae190b).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_audio_restart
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
F1 = 19
APP = """#include <enaga/app.hpp>
extern "C" { volatile uint32_t g_done; }
namespace {
constexpr uint32_t kCc = 0x01C00000u, kEsr = kCc + 0x1010, kIpr = kCc + 0x1068, kIcr = kCc + 0x1070;
constexpr uint32_t kChannel = 30, kBit = 1u << kChannel, kParam = kCc + 0x4000 + 0x20 * kChannel;
constexpr uint32_t kDmaqnum3 = kCc + 0x024C, kShift = 4 * (kChannel - 24);
volatile uint32_t &reg(uint32_t a) { return *reinterpret_cast<volatile uint32_t *>(a); }
uint32_t address(const void *p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); }
}
class T : public enaga::App {
    bool init() override { src_ = new uint8_t[1u << 20]; dst_ = new uint8_t[1u << 20]; return true; }
    void update(uint32_t) override {
        if (!asked_ || started_) return;
        started_ = true;
        const uint32_t was = reg(kDmaqnum3);
        reg(kDmaqnum3) = was & ~(7u << kShift);                      // channel 30 on queue 0, the audio's
        reg(kParam + 0x00) = 1u << 23 | 1u << 20 | kChannel << 12 | 1u << 2;   // ITCCHEN, TCINTEN, TCC 30, AB
        reg(kParam + 0x04) = address(src_);
        reg(kParam + 0x08) = 1u << 16 | 4096u;                       // BCNT 1, ACNT 4 KiB
        reg(kParam + 0x0C) = address(dst_);
        reg(kParam + 0x10) = 4096u << 16 | 4096u;
        reg(kParam + 0x14) = 0xFFFFu;
        reg(kParam + 0x18) = 4096u << 16 | 4096u;
        reg(kParam + 0x1C) = 256;                                    // 256 transfers of 4 KiB, chained
        reg(kIcr) = kBit;
        reg(kEsr) = kBit;
        while (!(reg(kIpr) & kBit)) {}
        reg(kIcr) = kBit;
        reg(kDmaqnum3) = was;
        g_done = 1;
    }
    void on_key(int key, bool down) override { if (key == ENAGA_KEY_F1 && down) asked_ = true; }
    void audio(const float *, float *out, uint32_t frames) override {
        for (uint32_t i = 0; i < frames; i++) { out[2 * i] = 0.5f; out[2 * i + 1] = -0.25f; }
    }
    uint8_t *src_ = nullptr, *dst_ = nullptr;
    bool asked_ = false, started_ = false;
};
ENAGA_APP(T)
"""


def build():
    folder = paths.BUILD / "audio_restart"
    folder.mkdir(parents=True, exist_ok=True)
    source = folder / "app.cpp"
    if not source.exists() or source.read_text() != APP:
        source.write_text(APP)
    built = build_app.build(folder, folder / "out", "HOGTC0")
    return built["package"], build_app.symbols(built["elf"])


def alternating(emu, start):
    """The kept audio from byte `start`: the number of words, and whether its nonzero words alternate in sign, as the
    app's 0.5 and -0.25 do when no word is lost or repeated."""
    count = (len(emu.audio) - start) // 4
    words = [w for w in struct.unpack(f"<{count}i", bytes(emu.audio[start:start + 4 * count])) if w]
    return len(words), all((a > 0) != (b > 0) for a, b in zip(words, words[1:]))


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class AudioRestart(unittest.TestCase):
    def test_a_stopped_transmitter_is_restarted(self):
        from emulate import Emulation
        package, sym = build()
        folder = paths.BUILD / "audio_restart" / "out"
        (folder / "APP.ENA").write_bytes(package)
        emu = Emulation(card_files={"/ENAGA/APPS/HOGTC0/APP.ENA": folder / "APP.ENA"}, keep_audio=True)
        self.addCleanup(emu.close)

        def run_ms(ms):
            self.assertIsNone(emu.run(int(ms * MS))["error"])

        run_ms(BOOT // MS)
        emu.cpu.write(emu.names["apps_next"], b"HOGTC0\0")         # as the menu would; CLR closes the menu
        run_ms(100)
        for down in (True, False):
            emu.key(CLR, down)
            run_ms(30)
        run_ms(100)
        self.assertEqual(alternating(emu, len(emu.audio) - 4 * 2000), (2000, True), "the app's audio before")
        self.assertEqual(emu.word("audio_restarts"), 0)
        for down in (True, False):                                   # F1: the transfers on queue 0
            emu.key(F1, down)
            run_ms(30)
        run_ms(300)
        done = struct.unpack("<I", emu.cpu.read(sym["g_done"], 4))[0]
        self.assertEqual(done, 1, "the transfers on queue 0 ended")
        self.assertEqual(emu.word("audio_restarts"), 1, emu.log())
        self.assertIn("AUDIO RESTARTED", emu.log())
        blocks = emu.word("audio_blocks")
        start = len(emu.audio)
        run_ms(200)
        self.assertGreater(emu.word("audio_blocks") - blocks, 140, "about 150 blocks in 200 ms")
        self.assertEqual(emu.word("audio_restarts"), 1)
        words, ok = alternating(emu, start)
        self.assertGreater(words, 14000, "200 ms of the app's audio after the restart")
        self.assertTrue(ok, "left and right one after the other")
        self.assertEqual(emu.report()["app_status"], "APP RUNNING")


if __name__ == "__main__":
    unittest.main()
