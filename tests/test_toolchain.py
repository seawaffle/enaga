"""The compiler's local fixes, checked on its output: no two-cycle "dp2" instruction (SPDP, float to double) with its
high register written again in the next cycle or in a branch's last delay slot (tools/patches/
gcc-13.3.0-tic6x-dp2-cost.patch, tools/check_dp2_slots.py). Several hundred small functions that convert floats to
doubles beside branches, as apps do (a clock's position, a value printed with %f), are built with the app flags at
each optimisation level; unpatched GCC 13.3 got 3 of them wrong at -O2. Then the firmware, the examples, the
template and the CHECK app, built here.

    python3 -B -m unittest tests.test_toolchain
"""
import random
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENAGA = HERE.parent
sys.path.insert(0, str(HERE.parent / "tools"))

import build_app  # noqa: E402
import check_dp2_slots  # noqa: E402
import paths  # noqa: E402


def conversions(seed=11, count=600):
    """C source: `count` functions mixing float-to-double conversions with branches."""
    rnd = random.Random(seed)
    out = ["int snprintf(char *, unsigned, const char *, ...); void use(double); volatile double sink;",
           "struct clk { float tick_len; double pos; int running; float bpm; } k;"]
    for i in range(count):
        a = rnd.choice(["c", "c > 3", "x > 0.5f", "t > 1.0", "n & 1", "k.running", "y < x"])
        b = rnd.choice(["(double)x", "x * 0.5", "(double)x + t", "t", "(double)(x + 1.0f)", "k.pos + k.tick_len",
                        "(double)k.bpm"])
        c = rnd.choice(["t * 2.0", "0.0", "(double)y", "t - (double)y", "-1.0", "k.pos"])
        body = rnd.choice([
            f"double r = {c}; if ({a}) r = {b}; return r;",
            f"return ({a}) ? {b} : {c};",
            f"double r = 0; for (int i = 0; i < n; i++) {{ if ({a}) r += {b}; else r -= {c}; }} return r;",
            f"if ({a}) {{ sink = {b}; return 1.0; }} return {c};",
            f"double r = {b}; while (n-- > 0) {{ if ({a}) break; r = {c}; }} return r;",
            f"char s[16]; if ({a}) snprintf(s, 16, \"%f\", x); else snprintf(s, 16, \"%f\", y); return s[0];",
            f"if ({a}) use(x); else use({c}); return 0;",
            f"for (int i = 0; i < n; i++) {{ if ({a}) k.pos += k.tick_len; else k.pos = {c}; }} return k.pos;",
            f"if ({a}) {{ k.pos = {b}; return k.pos * x; }} k.tick_len = (float)({c}); return y;",
        ])
        out.append(f"double f{i}(float x, float y, double t, int c, int n) {{ {body} }}")
    return "\n".join(out) + "\n"


@unittest.skipUnless(build_app.tools_present(), "needs the toolchain")
class Toolchain(unittest.TestCase):
    def test_no_dp2_write_a_cycle_early(self):
        flags = [f for f in build_app.CFLAGS if f not in ("-O2", "-Wall", "-Wextra", "-Werror")]
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "conversions.c"
            source.write_text(conversions())
            for level in ("-O1", "-O2", "-O3", "-Os"):
                with self.subTest(level=level):
                    obj = Path(folder) / f"conversions{level}.o"
                    subprocess.run([str(build_app.GCC), *flags, level, "-c", str(source), "-o", str(obj)], check=True)
                    self.assertGreater(subprocess.run([str(check_dp2_slots.OBJDUMP), "-d", str(obj)],
                                                      capture_output=True, text=True).stdout.count("spdp"), 500)
                    self.assertEqual(check_dp2_slots.check(obj), [])

    def test_the_firmware_and_apps(self):
        # Built here, not taken from whatever an earlier test left: tests/run.py gives each file an empty folder.
        from emulate import firmware_build
        built = [firmware_build.build()["elf"]]
        for app in [*sorted(p for p in (ENAGA / "examples").iterdir() if p.is_dir()), ENAGA / "template",
                    HERE / "unit" / "check"]:
            built.append(build_app.build(app, paths.BUILD / "apps" / app.name)["elf"])
        for path in built:
            with self.subTest(path=path.relative_to(paths.BUILD)):
                self.assertEqual(check_dp2_slots.check(path), [])


if __name__ == "__main__":
    unittest.main()
