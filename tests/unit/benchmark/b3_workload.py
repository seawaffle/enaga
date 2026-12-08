"""Benchmark B3 (docs/benchmark-plan.md): the stock-sized workload (tests/apps/capacity) on the unit at several
sizes, knob A setting the tracks and knob B the voices a track. CAPACITY has the library built by cl6x, CAPACG by
GCC. The app logs six "MIX ..." lines every 3 s: its load, the mean and worst cycles of the callback, and each
part's mean cycles. A size that runs so far over the budget that Enaga drops the app is recorded as dropped, and
the app is started again for the next. The app starts at 4 x 4, which fits with either build; between
sizes the knob that lowers the load turns first. Results go to benchmark.json."""
import json
import re

SIZES = {"CAPACITY": [(4, 4), (10, 4), (10, 0), (10, 2), (10, 8), (16, 4), (10, 12), (16, 8)],
         "CAPACG": [(4, 4), (10, 2)]}


def save(u, key, value):
    path = u.out / "benchmark.json"
    data = json.loads(path.read_text()) if path.exists() else {}
    data[key] = value
    path.write_text(json.dumps(data, indent=1) + "\n")


def running(u, name):
    """Whether it still runs: STATUS's APP keeps the name of an app Enaga dropped (unit session 20), APP_STATUS
    doesn't."""
    status = u.status()
    return status.get("APP") == name and status.get("APP_STATUS") == "APP RUNNING"


def figures(u, tracks, voices, seconds=8.0):
    """The last full group of MIX lines logged for this size within `seconds`."""
    group, last, end = None, None, u.client.clock() + seconds
    while u.client.clock() < end:
        for text in u.logs(0.5):
            m = re.match(r"MIX T(\d+) V(\d+) LOAD (\d+) (\d+) OVR (\d+)$", text)
            if m:
                group = dict(tracks=int(m[1]), voices=int(m[2]), load_average=int(m[3]), load_max=int(m[4]),
                             overruns=int(m[5]), parts={}) if (int(m[1]), int(m[2])) == (tracks, voices) else None
                continue
            if group is None:
                continue
            m = re.match(r"MIX TOTAL (\d+) WORST (\d+)$", text)
            if m:
                group["total"], group["worst"] = int(m[1]), int(m[2])
                continue
            m = re.match(r"MIX (\w+) (\d+) (\w+) (\d+)$", text)
            if m:
                group["parts"][m[1]], group["parts"][m[3]] = int(m[2]), int(m[4])
                if len(group["parts"]) == 8:
                    last = group
    return last


def run(u):
    results = {}
    for name, sizes in SIZES.items():
        u.step(f"{name} from RAM")
        u.run_app(name)
        u.wait(2.0)
        tracks, voices = 4, 4                        # the app's own start
        for want_tracks, want_voices in sizes:
            key = f"{name.lower()} {want_tracks}x{want_voices}"
            if not running(u, name):
                u.step(f"{name} again")
                u.run_app(name)
                u.wait(2.0)
                tracks, voices = 4, 4
            u.step(f"{key}")
            turns = [("A", want_tracks - tracks), ("B", want_voices - voices)]
            for knob, detents in sorted(turns, key=lambda t: t[1]):   # the lowering turn first
                if detents:
                    u.turn(knob, detents)
            tracks, voices = want_tracks, want_voices
            figures(u, tracks, voices, 4.0)              # the first group may straddle the change
            group = figures(u, tracks, voices, 8.0)
            if not running(u, name):
                results[key] = {"dropped": True, "status": u.status().get("APP_STATUS")}
                u.check(True, f"{key}: over the budget, dropped ({results[key]['status']})")
                continue
            results[key] = group
            u.check(group is not None, f"{key}: " + (f"total {group['total']}, load {group['load_average']}"
                                                     f"/{group['load_max']}, overruns {group['overruns']}"
                                                     if group else "no figures"))
    save(u, "b3", results)
