"""Unit session 40: the stress app (tests/apps/stress) in four mixes, 120 s each, to find what session 39's
underruns and lost frames came from. Sent as STRESSQT (session 39's 64 KiB player rings; since unit session 41
STRESS itself has 256 KiB), STRESSQ (as STRESS), STRESSQS (no saves) and STRESSQL (no region loads); each makes its
own S24.WAV in its folder. Only that every sample that came was
right is checked; the underruns, losses and timings go to <name>.json. Run with USB audio busy, as session 39's
stress run; quiet_mix.py runs STRESSQ again with it closed."""
import importlib.util
from pathlib import Path

_spec = importlib.util.spec_from_file_location("unit_stress_run", Path(__file__).with_name("stress.py"))
_stress = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_stress)

MIXES = ("STRESSQT", "STRESSQ", "STRESSQS", "STRESSQL")


def run(u):
    for package in MIXES:
        _stress.stress(u, package, timing=False)
