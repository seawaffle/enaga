"""Enaga recovers from an app that fails: fatal() and a CPU exception from its main loop and its audio, a hang in
each (the software watchdog), a hang with interrupts off (the backstop), and a main loop saving to the card without
end (card work feeds the watchdog for 5 s of one call, no longer). The crash test app (tests/apps/crash) for each, as test_e1 does on the emulator; its
STEP 7-9 need an SWE put in memory, which the debug port cannot write, so they stay test_e1's. STEP 10 writes
/SAMPLES/LOOP.BIN (64 bytes) on the card."""
import re

CASES = (("STEP1", "main crash", 5.0), ("STEP2", "audio crash", 5.0), ("STEP3", "CPU EXCEPTION", 5.0),
         ("STEP4", "CPU EXCEPTION", 5.0), ("STEP5", "APP NOT RESPONDING", 5.0), ("STEP6", "APP HUNG IN AUDIO", 5.0),
         ("STEP10", "APP NOT RESPONDING", 10.0), ("STEP11", "APP HUNG, INTERRUPTS OFF", 5.0))


def run(u):
    for key, reason, timeout in CASES:
        u.step(f"CRASH, {key}: {reason}")
        since = u.mark()
        u.run_app("CRASH")
        u.expect_log(r"^crash ready$", since=since)
        try:
            u.press(key)
        except TimeoutError:                      # a hung main loop answers nothing until the app is dropped
            u.say("    (no answer to the key while the app holds the main loop)")
        u.expect_log(r"^FATAL$", timeout=timeout, since=since)
        u.expect_log("^" + re.escape(reason) + "$", since=since)
        u.expect_status("APP_STATUS", r"^APP STOPPED$")
        u.check(u.client.hello().startswith("ENAGA "), "Enaga still answers")
