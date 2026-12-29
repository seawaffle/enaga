"""Unit session 40: the stress app's STRESSQ mix (tests/unit/mixes.py) again, run with USB audio closed: whether the
USB traffic is part of session 39's underruns. Its results go to stressq-quiet.json."""
import importlib.util
from pathlib import Path

_spec = importlib.util.spec_from_file_location("unit_stress_run", Path(__file__).with_name("stress.py"))
_stress = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_stress)


def run(u):
    _stress.stress(u, "STRESSQ", timing=False)
