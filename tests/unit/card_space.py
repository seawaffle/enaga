"""The card's free space (files::space, STATUS CARD_SPACE): STATUS's count after the last mount, then tests/apps/space
sent from memory, which asks, saves 1 MiB in its folder (/ENAGA/DATA/TRY/SPACE) and removes it, asking after each.
Its free space must agree with STATUS and move by the file. Compare FREE_KIB with what the computer shows for the
card (the brief says how)."""
import re


def run(u):
    u.step("STATUS CARD_SPACE")
    status = u.status().get("CARD_SPACE", "")
    u.check(re.fullmatch(r"0 FREE_KIB \d+ TOTAL_KIB [1-9]\d* COUNT_MS \d+ COUNTS [1-9]\d*", status), f"CARD_SPACE {status}")
    u.step("the space app")
    since = u.mark()
    u.run_app("SPACE")
    u.expect_log(r"^SPACE DONE$", timeout=20, since=since)
    rows = [list(map(int, t.split()[1:])) for t in u.log_seen[since:] if re.fullmatch(r"SPACE -?\d+ \d+ \d+", t)]
    if not u.check(len(rows) == 3 and all(r[0] == 0 for r in rows), f"three answers, all ok: {rows}"):
        return
    (_, free0, total), (_, free1, _), (_, free2, _) = rows
    fields = status.split()
    u.check(total == int(fields[4]), f"the app's size is STATUS's: {total} KiB")
    u.check(0 <= int(fields[2]) - free0 < 1024, f"its free space is STATUS's, less its folder: {free0} KiB")
    u.check(1024 <= free0 - free1 < 1024 + 1024, f"1 MiB saved takes its clusters: {free0 - free1} KiB")
    u.check(0 <= free0 - free2 < 1024, f"removed, they come back: {free0 - free2} KiB still used (its folder)")
