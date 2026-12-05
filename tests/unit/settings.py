"""The SETTINGS page from the menu: a change is applied and written to /ENAGA/SETTINGS.TXT when the page closes,
and only then. MIDI CH is the setting changed, and it is put back as it was before the script ends."""


def open_settings(u):
    """From the menu: down to its last line (STATUS), up three to SETTINGS (past STOCK FIRMWARE, on a SmplTrek, and
    USB DRIVE), OK; then down to MIDI CH."""
    for _ in range(30):
        u.press("DOWN")
    for _ in range(3):
        u.press("UP")
    u.press("OK")
    u.wait(0.2)
    for _ in range(5):                            # VOLUME, BRIGHTNESS, PADS, AUTO OFF, SPEAKER, MIDI CH
        u.press("DOWN")


def visit(u, name, *keys):
    """SETTINGS opened, `keys` pressed on MIDI CH, OK; whether the page said it saved within 2 s."""
    since = u.mark()
    open_settings(u)
    for key in keys:
        u.press(key)
    u.screen(name)
    u.press("OK")
    u.wait(2.0)
    return any(text == "SETTINGS SAVED" for text in u.log_seen[since:])


def run(u):
    u.step("TONE running, the menu open")
    since = u.mark()
    u.run_app("TONE")
    u.expect_log(r"^tone ready$", since=since)
    u.press("F1", "POWER")
    u.wait(0.3)
    u.step("MIDI CH up and down again before the page closes: nothing to save")
    u.check(not visit(u, "same", "RIGHT", "LEFT"), "not saved: nothing changed")
    u.step("MIDI CH changed: saved as the page closes; then changed back, saved again")
    if visit(u, "changed", "RIGHT"):
        u.check(True, "MIDI CH one up: saved")
        u.check(visit(u, "back", "LEFT"), "MIDI CH back down: saved")
    else:                                         # it was 16 already
        u.check(visit(u, "changed", "LEFT"), "MIDI CH one down (it was 16): saved")
        u.check(visit(u, "back", "RIGHT"), "MIDI CH back up: saved")
    u.step("the menu closed: TONE runs")
    u.press("F1", "POWER")
    u.expect_status("APP_STATUS", r"^APP RUNNING$")
