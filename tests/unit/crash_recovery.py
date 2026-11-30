"""Enaga recovers from an app that fails: fatal() and a CPU exception from its main loop and its audio, and a hang
in each (the software watchdog). The crash test app (tests/apps/crash) for each, as test_e1 does on the emulator."""
import re

CASES = (("STEP1", "main crash"), ("STEP2", "audio crash"), ("STEP3", "CPU EXCEPTION"), ("STEP4", "CPU EXCEPTION"),
         ("STEP5", "APP NOT RESPONDING"), ("STEP6", "APP HUNG IN AUDIO"))


def run(u):
    for key, reason in CASES:
        u.step(f"CRASH, {key}: {reason}")
        since = u.mark()
        u.run_app("CRASH")
        u.expect_log(r"^crash ready$", since=since)
        u.press(key)
        u.expect_log(r"^FATAL$", since=since)
        u.expect_log("^" + re.escape(reason) + "$", since=since)
        u.expect_status("APP_STATUS", r"^APP STOPPED$")
        u.check(u.client.hello().startswith("ENAGA "), "Enaga still answers")
