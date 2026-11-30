"""The debug port and Enaga's state: the greeting, STATUS, the screen."""
import re

NAMES = ("VERSION", "BUILD", "APP", "APP_STATUS", "CRASH", "AUDIO", "USB_SPEED")


def run(u):
    u.step("hello")
    hello = u.client.hello()
    u.check(re.fullmatch(r"ENAGA \d+\.\d+\.\d+ \d+", hello) and int(hello.split()[-1]) >= 7,
            f"{hello} (protocol 7 or later: apps can be sent)")
    u.step("STATUS")
    status = u.status()
    for name in NAMES:
        u.check(name in status, f"STATUS has {name}: {status.get(name)}")
    u.check(status.get("CRASH") == "-", "no crash recorded since power-on")
    u.step("the screen")
    frame = u.screen("start")
    u.check(len(frame) == 128 and all(len(row) == 128 and max(row) <= 15 for row in frame), "a whole frame, greys 0-15")
