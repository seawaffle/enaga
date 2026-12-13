"""memcpy and memset on the emulator's C674x: the firmware's (firmware/hal/libc_min.c) and the app runtime's
(runtime/runtime.cpp), called directly. Every source and destination offset 0-7 against lengths 0-40 and a few
long ones: the bytes copied, nothing around them touched, the destination returned. A misaligned word access
doesn't fault on this chip but rounds the address down, so a wrong head or tail shows as wrong bytes here. Also
the speed: 512 bytes aligned in under 400 cycles, misaligned in under 1,300 (6 cycles a byte as an unpipelined
loop). memset likewise, each value's low byte only: 512 aligned bytes in under 200 cycles (1 a byte as a byte loop).

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest discover -s tests -p test_memcpy.py -v
"""
import random
import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(ENAGA / "tools"))
sys.path.insert(0, str(HERE))

import build_app  # noqa: E402
import paths  # noqa: E402
from test_e0 import WORK  # noqa: E402

SCRATCH, SCRATCH_SIZE = 0xC6000000, 0x20000     # outside both images
STACK = SCRATCH + SCRATCH_SIZE - 8
SOURCE, DESTINATION = SCRATCH, SCRATCH + 0x8000
LENGTHS = [*range(41), 63, 64, 65, 255, 512, 1027]


def firmware_elf():
    subprocess.run([sys.executable, "-B", str(ENAGA / "firmware" / "build.py")], check=True, capture_output=True)
    return paths.BUILD / "firmware" / "enaga.elf"


@unittest.skipUnless(build_app.tools_present(), "tic6x GCC not built (tools/build_tic6x_*.sh)")
@unittest.skipUnless(paths.emulator_present(), "ENAGA_EMULATOR not set to the SmplTrek emulator directory")
class Memcpy(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths.use_emulator()
        cls.images = {"firmware": firmware_elf(),
                      "runtime": build_app.build(HERE / "apps" / "memcpy", WORK / "memcpy-runtime")["elf"]}

    def call(self, cpu, function, destination, source, length):
        """memcpy(destination, source, length), or memset(destination, value, length) with the value as source: its
        return value and the cycles it took."""
        cpu.reset(function)
        cpu.set_register("a4", destination)
        cpu.set_register("b4", source)
        cpu.set_register("a6", length)
        cpu.set_register("b15", STACK)
        start = cpu.cycles()
        state = cpu.run(1_000_000)
        self.assertEqual(state["status"], "returned", (destination, source, length))
        return state["registers"]["a4"], state["cycles"] - start

    def check_image(self, name):
        from cpu import CPU, READ, WRITE
        elf = self.images[name]
        with CPU() as cpu:
            cpu.load_elf(elf)
            cpu.map(SCRATCH, SCRATCH_SIZE, READ | WRITE)
            function = build_app.symbols(elf)["memcpy"]
            pattern = bytes(random.Random(1).randrange(256) for _ in range(0x1000))
            cpu.write(SOURCE, pattern)
            for length in LENGTHS:
                for s in range(8):
                    for d in range(8):
                        cpu.write(DESTINATION, b"\xEE" * 0x1100)
                        returned, _ = self.call(cpu, function, DESTINATION + 8 + d, SOURCE + s, length)
                        self.assertEqual(returned, DESTINATION + 8 + d)
                        got = cpu.read(DESTINATION, 0x1100)
                        want = b"\xEE" * (8 + d) + pattern[s:s + length] + b"\xEE" * (0x1100 - 8 - d - length)
                        self.assertEqual(got, want, f"{name}: length {length}, source +{s}, destination +{d}")
            cpu.write(DESTINATION, bytes(512))
            _, cycles = self.call(cpu, function, DESTINATION, SOURCE, 512)
            self.assertLess(cycles, 400, f"{name}: 512 aligned bytes in {cycles} cycles")
            _, cycles = self.call(cpu, function, DESTINATION, SOURCE + 1, 512)
            self.assertLess(cycles, 1300, f"{name}: 512 misaligned bytes in {cycles} cycles")

            fill = build_app.symbols(elf)["memset"]
            for length in LENGTHS:
                for d in range(8):
                    cpu.write(DESTINATION, b"\xEE" * 0x1100)
                    returned, _ = self.call(cpu, fill, DESTINATION + 8 + d, 0x1A5 + length, length)
                    self.assertEqual(returned, DESTINATION + 8 + d)
                    got = cpu.read(DESTINATION, 0x1100)
                    want = b"\xEE" * (8 + d) + bytes([(0xA5 + length) & 0xFF]) * length + b"\xEE" * (0x1100 - 8 - d - length)
                    self.assertEqual(got, want, f"{name} memset: length {length}, destination +{d}")
            _, cycles = self.call(cpu, fill, DESTINATION, 0, 512)
            self.assertLess(cycles, 200, f"{name} memset: 512 aligned bytes in {cycles} cycles")

    def test_firmware(self):
        self.check_image("firmware")

    def test_runtime(self):
        self.check_image("runtime")


if __name__ == "__main__":
    unittest.main()
