"""USB audio at high speed with all 18 channels to the computer: test_usb_audio_high.py's tests on interface 5.
A file of its own so that tests/run.py runs it beside the others.

    ENAGA_EMULATOR=/path/to/emulator python3 -B -m unittest tests.test_usb_audio_all
"""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
sys.path.insert(0, str(HERE))

import test_usb_audio_high as high  # noqa: E402  (as a module: its class isn't collected again here)
from test_usb_audio import EP_ALL  # noqa: E402


class UsbAudioHighSpeedAll(high.UsbAudioHighSpeed):
    """The same with all 18 channels to the computer (interface 5, endpoint 0x84: Main and Out 1-8): Main is the
    first pair of each 36-byte frame."""
    IN_FRAME = 36
    ITF_IN = 5
    EP = EP_ALL
    LOG = "IN18"


if __name__ == "__main__":
    unittest.main()
