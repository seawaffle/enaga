#!/usr/bin/env python3
"""Serve the screen page (index.html beside this) on localhost and open it in the browser. Web MIDI, which the page
talks to the unit's debug port with, works only on a secure page, and localhost is one (docs/usb-debug.md "The
screen in a browser").

    python3 -B tools/screen/serve.py              # http://localhost:8765/
    python3 -B tools/screen/serve.py --port 9000 --no-browser

Listens on 127.0.0.1 only. Chrome or Edge; the page asks once for MIDI access with SysEx.
"""
import argparse
import functools
import http.server
import webbrowser
from pathlib import Path

HERE = Path(__file__).resolve().parent


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--no-browser", action="store_true", help="only serve")
    args = ap.parse_args()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(HERE))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", args.port), handler)
    url = f"http://localhost:{args.port}/"
    print(f"the screen page at {url} (Ctrl-C to stop)")
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
