"""The app's background worker (enaga::worker, firmware/kernel/worker.c) on the emulator, each case a small app made
here: a job of several seconds with the app's update() and audio carrying on, a second start refused, a job that
never yields dropped by the watchdog, the wind-up when the app stops (a job that returns in time and one that
doesn't), the job paused while the menu is open, a fault in the job, and its stack overflowing.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_worker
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
F1 = 19
HEAD = """#include <enaga/app.hpp>
#include <enaga/files.hpp>
extern "C" { volatile uint32_t g_loops, g_updates, g_done, g_again, g_stopped, g_wound; }
[[maybe_unused]] static void busy() { for (int i = 0; i < 2000; i++) __asm__ volatile(""); }
"""


def build(key, code):
    folder = paths.BUILD / "worker" / key
    folder.mkdir(parents=True, exist_ok=True)
    source = folder / "app.cpp"
    if not source.exists() or source.read_text() != HEAD + code:
        source.write_text(HEAD + code)
    built = build_app.build(folder, folder / "out", key.upper())
    return built["package"], build_app.symbols(built["elf"])


@unittest.skipUnless(paths.emulator_present() and build_app.tools_present(), "needs ENAGA_EMULATOR and the toolchain")
class Worker(unittest.TestCase):
    def emulate(self, key, code, ms=0):
        from emulate import Emulation
        package, self.sym = build(key, code)
        folder = paths.BUILD / "worker" / key / "out"
        (folder / "APP.ENA").write_bytes(package)
        self.emu = Emulation(card_files={f"/ENAGA/APPS/{key.upper()}/APP.ENA": folder / "APP.ENA"})
        self.addCleanup(self.emu.close)
        self.run_ms(BOOT // MS + ms)
        return self.emu

    def run_ms(self, ms):
        self.assertIsNone(self.emu.run(int(ms * MS))["error"])

    def value(self, name):
        return struct.unpack("<I", self.emu.cpu.read(self.sym[name], 4))[0]

    def test_a_long_job_leaves_the_app_live(self):
        # Two seconds of work in small steps, yielding after each: update() keeps running (a pass at least every
        # 1.33 ms audio block, so over 1,000 in the time), audio has no overrun, a second start is refused while the
        # job runs, and running() goes false when it returns.
        emu = self.emulate("long", """
class T : public enaga::App {
    bool init() override {
        enaga::worker::start(this, [](void *) {
            uint32_t start = enaga::ms();
            while (enaga::ms() - start < 2000) { busy(); g_loops = g_loops + 1; enaga::worker::yield(); }
            g_done = g_updates;
        });
        g_again = enaga::worker::start(this, [](void *) {}) ? 2 : 1;      // refused: 1
        return true;
    }
    void update(uint32_t) override { g_updates = g_updates + 1; if (g_done && !enaga::worker::running()) g_stopped = 1; }
    void audio(const float *, float *out, uint32_t frames) override { for (uint32_t i = 0; i < 2 * frames; i++) out[i] = 0; }
};
ENAGA_APP(T)
""")
        self.run_ms(2500)
        report = emu.report()
        self.assertEqual(report["app_status"], "APP RUNNING", report["log"])
        self.assertEqual(self.value("g_again"), 1)
        self.assertGreater(self.value("g_done"), 1000)                 # updates while the job ran
        self.assertGreater(self.value("g_loops"), 1000)
        self.assertEqual(self.value("g_stopped"), 1)
        self.assertEqual(report["audio_overruns"], 0)
        self.assertGreater(emu.word("worker_slices"), 1000)

    def test_a_job_that_never_yields_is_dropped(self):
        emu = self.emulate("hog", """
class T : public enaga::App {
    bool init() override { enaga::worker::start(this, [](void *) { for (;;) g_loops = g_loops + 1; }); return true; }
};
ENAGA_APP(T)
""", ms=1500)
        report = emu.report()
        self.assertFalse(report["app_running"])
        self.assertEqual(report["crash_reason"], "APP NOT RESPONDING")
        self.assertEqual(emu.word("kernel_crashed"), 0)
        self.assertEqual(emu.word("worker_executing"), 0)

    def test_stopping_lets_the_job_wind_up_before_stop(self):
        # POWER switches off: yield() returns false, the job writes its file and returns, and only then stop() runs.
        emu = self.emulate("windup", """
class T : public enaga::App {
    bool init() override {
        enaga::worker::start(this, [](void *) {
            while (enaga::worker::yield()) { busy(); g_loops = g_loops + 1; }
            g_wound = 1;
            enaga::files::save("/SAMPLES/JOB.TXT", "WOUND UP", 8);
        });
        return true;
    }
    void stop() override {
        const char *text = g_wound ? "AFTER" : "BEFORE";
        enaga::files::save("/SAMPLES/STOP.TXT", text, g_wound ? 5 : 6);
    }
};
ENAGA_APP(T)
""", ms=200)
        self.assertGreater(self.value("g_loops"), 0)
        emu.power_off()
        self.assertEqual(emu.card_file("/SAMPLES/JOB.TXT"), b"WOUND UP")
        self.assertEqual(emu.card_file("/SAMPLES/STOP.TXT"), b"AFTER")

    def test_a_job_that_ignores_the_stop_is_dropped_after_half_a_second(self):
        emu = self.emulate("deaf", """
class T : public enaga::App {
    bool init() override { enaga::worker::start(this, [](void *) { for (;;) { busy(); g_loops = g_loops + 1; enaga::worker::yield(); } }); return true; }
    void stop() override { enaga::files::save("/SAMPLES/STOP.TXT", "STOPPED", 7); }
};
ENAGA_APP(T)
""", ms=200)
        emu.power_off()
        self.run_ms(1000)                                               # the 0.5 s wind-up, then stop()
        self.assertEqual(emu.card_file("/SAMPLES/STOP.TXT"), b"STOPPED")
        self.assertNotIn("FATAL", emu.report()["log"])

    def test_the_job_pauses_while_the_menu_is_open(self):
        from emulate import POWER_PIN
        emu = self.emulate("paused", """
class T : public enaga::App {
    bool init() override { enaga::worker::start(this, [](void *) { for (;;) { busy(); g_loops = g_loops + 1; enaga::worker::yield(); } }); return true; }
};
ENAGA_APP(T)
""", ms=100)
        emu.key(F1, True)                                               # F1 + POWER: the menu
        self.run_ms(30)
        emu.cpu.gpio_input(*POWER_PIN, True)
        self.run_ms(100)
        emu.cpu.gpio_input(*POWER_PIN, False)
        self.run_ms(30)
        emu.key(F1, False)
        self.run_ms(100)
        self.assertEqual(emu.word("menu_active"), 1)
        before = self.value("g_loops")
        self.run_ms(500)
        self.assertEqual(self.value("g_loops"), before)
        self.assertGreater(before, 0)

    def test_a_fault_in_the_job_drops_the_app_not_the_kernel(self):
        emu = self.emulate("fault", """
class T : public enaga::App {
    bool init() override {
        enaga::worker::start(this, [](void *) { for (int i = 0; i < 200; i++) { busy(); enaga::worker::yield(); } enaga::fatal("JOB FAULT"); });
        return true;
    }
};
ENAGA_APP(T)
""", ms=1000)
        report = emu.report()
        self.assertFalse(report["app_running"])
        self.assertEqual(report["crash_reason"], "JOB FAULT")
        self.assertEqual(emu.word("kernel_crashed"), 0)

    def test_a_job_overflowing_its_stack_is_stopped(self):
        # 40 frames of 8 KiB is 320 KiB, past the job's 256 KiB: the guard words at the bottom catch it.
        emu = self.emulate("deep", """
static uint32_t dig(int depth) {
    volatile uint8_t frame[8192];
    for (int i = 0; i < 8192; i += 64) frame[i] = uint8_t(depth);
    if (depth == 0) { for (int i = 0; i < 100000; i++) enaga::worker::yield(); return 0; }
    return dig(depth - 1) + frame[64];
}
class T : public enaga::App {
    bool init() override { enaga::worker::start(this, [](void *) { g_loops = dig(40); }); return true; }
};
ENAGA_APP(T)
""", ms=500)
        report = emu.report()
        self.assertFalse(report["app_running"])
        self.assertEqual(report["crash_reason"], "APP WORKER STACK")
        self.assertEqual(emu.word("kernel_crashed"), 0)


if __name__ == "__main__":
    unittest.main()
