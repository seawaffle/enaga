"""The Enaga menu over a running app: F1 + POWER opens it and pauses the app (its keys go to the menu, not the
app), F1 + POWER again closes it and the app has its keys back."""


def note_on_after(u, key):
    """Whether pressing `key` made TONE log a note within a second."""
    since = u.mark()
    u.press(key)
    u.wait(1.0)
    return any(text == "note on" for text in u.log_seen[since:])


def run(u):
    u.step("TONE running, STEP 1 plays its note")
    since = u.mark()
    u.run_app("TONE")
    u.expect_log(r"^tone ready$", since=since)
    u.check(note_on_after(u, "STEP1"), "STEP 1 reaches TONE")
    u.press("STEP1")                              # its note off
    tone = u.screen("tone")
    u.step("F1 + POWER: the menu, TONE paused")
    u.press("F1", "POWER")
    u.wait(0.3)
    menu = u.screen("menu")
    u.check(menu != tone, "the screen changed to the menu")
    u.check(not note_on_after(u, "STEP1"), "STEP 1 does not reach TONE while the menu is open")
    u.expect_status("APP_STATUS", r"^APP RUNNING$")
    u.step("F1 + POWER again: TONE back")
    u.press("F1", "POWER")
    u.wait(0.3)
    u.check(note_on_after(u, "STEP1"), "STEP 1 reaches TONE again")
    u.press("STEP1")
    u.screen("tone-again")
