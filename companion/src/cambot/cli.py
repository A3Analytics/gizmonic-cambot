"""`cambot`: start the companion and open it in the browser."""

from __future__ import annotations

import argparse
import errno
import webbrowser

from cambot import __version__
from cambot.server import make_server
from cambot.store import config_dir

DEFAULT_PORT = 8766


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="cambot", description="Companion app for Gizmonic Cambot cameras.")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"local port (default {DEFAULT_PORT})")
    parser.add_argument("--no-browser", action="store_true", help="do not open a browser window")
    parser.add_argument("--version", action="version", version=f"cambot {__version__}")
    args = parser.parse_args(argv)

    try:
        server = make_server(args.port, sync=True)
    except OSError as exc:
        if exc.errno != errno.EADDRINUSE or args.port != DEFAULT_PORT:
            parser.exit(1, f"cambot: cannot listen on port {args.port}: {exc.strerror}\n")
        server = make_server(0, sync=True)  # default port busy: take any free one

    url = f"http://127.0.0.1:{server.server_address[1]}/"
    print(f"cambot {__version__} at {url}")
    print(f"settings in {config_dir()}")
    print("history sync: on (history.sqlite in that folder)")
    # Flushed so that a script or an agent reading a pipe sees the address.
    print("Press Ctrl+C to stop.", flush=True)
    if not args.no_browser:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0
