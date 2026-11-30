"""Apps sent from the computer: one started from RAM, one installed (as UNITTEST) and started from the card."""


def run(u):
    u.step("TONE from RAM")
    since = u.mark()
    u.run_app("TONE")
    u.expect_log(r"^tone ready$", since=since)
    u.expect_status("APP", r"^TONE$")
    u.screen("tone")
    u.step("TONE installed as /ENAGA/APPS/UNITTEST and started from the card")
    since = u.mark()
    u.install_app("TONE", "UNITTEST", run=True)
    u.expect_log(r"^tone ready$", since=since)
    u.expect_status("APP_STATUS", r"^APP RUNNING$")
