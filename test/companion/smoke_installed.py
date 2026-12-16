#!/usr/bin/env python3
"""Check an installed `cambot`, or a built wheel and sdist. Standard library only.

    python test/companion/smoke_installed.py --dist companion/dist
    python test/companion/smoke_installed.py --run cambot
    python test/companion/smoke_installed.py --run uvx --from /path/x.whl cambot

--dist: the wheel and the sdist hold every file that is under
companion/src/cambot in this checkout, the license text, and nothing that looks
like a secret.

--run: start the command on a free port, from an empty folder with an empty
CAMBOT_HOME and no PYTHONPATH, and fetch every file in static/ over HTTP.
Everything after --run is the command.

CI and the PyPI publish workflow run it. pytest does not collect it.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import threading
import urllib.request
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
PACKAGE = REPO / "companion" / "src" / "cambot"
VERSION = re.search(r'__version__ = "([^"]+)"', (PACKAGE / "__init__.py").read_text()).group(1)
SUSPECT = re.compile(r"(^|/)(\.env|secrets\..*|.*(_pw|_password|_api_key)\.txt|cameras\.json|tokens\.json|.*\.sqlite)$")
START_TIMEOUT_S = 120  # uvx may have to download an interpreter first


def files_in(folder: Path) -> list[Path]:
    return [
        p for p in sorted(folder.rglob("*"))
        if p.is_file() and "__pycache__" not in p.parts and not p.name.startswith(".")
    ]


def one(dist: Path, pattern: str) -> Path:
    found = list(dist.glob(pattern))
    if len(found) != 1:
        raise SystemExit(f"expected one {pattern} in {dist}, found {[p.name for p in found]}")
    return found[0]


def check_dist(dist: Path) -> None:
    wheel, sdist = one(dist, "*.whl"), one(dist, "*.tar.gz")
    with zipfile.ZipFile(wheel) as z:
        in_wheel = {n: z.read(n) for n in z.namelist()}
    with tarfile.open(sdist) as t:
        in_sdist = {
            m.name.split("/", 1)[1]: t.extractfile(m).read() for m in t.getmembers() if m.isfile()
        }
    source = {p.relative_to(PACKAGE.parent).as_posix(): p.read_bytes() for p in files_in(PACKAGE)}
    for label, held, prefix in ((wheel.name, in_wheel, ""), (sdist.name, in_sdist, "src/")):
        wrong = [n for n, data in source.items() if held.get(prefix + n) != data]
        if wrong:
            raise SystemExit(f"{label}: missing or different: {', '.join(wrong)}")
        text = (REPO / "licenses" / "Apache-2.0.txt").read_bytes()
        if not any(n.endswith("LICENSE.txt") and data == text for n, data in held.items()):
            raise SystemExit(f"{label}: has no copy of licenses/Apache-2.0.txt")
        suspect = [n for n in held if SUSPECT.search(n)]
        if suspect:
            raise SystemExit(f"{label}: should not be packaged: {', '.join(suspect)}")
        if not label.startswith(f"cambot-{VERSION}"):
            raise SystemExit(f"{label}: not version {VERSION}")
        print(f"ok {label}: {len(held)} files")


def get(url: str, headers: dict | None = None) -> tuple[bytes, str]:
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers or {}), timeout=10) as r:
        return r.read(), r.headers.get_content_type()


def check_run(command: list[str]) -> None:
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        cwd = Path(tmp) / "cwd"
        cwd.mkdir()
        env = {k: v for k, v in os.environ.items() if k not in ("PYTHONPATH", "PYTHONHOME")}
        env.update(CAMBOT_HOME=str(Path(tmp) / "home"), PYTHONUNBUFFERED="1")
        proc = subprocess.Popen(
            [*command, "--port", "0", "--no-browser"],
            cwd=cwd, env=env, stdout=subprocess.PIPE, text=True,
        )
        timer = threading.Timer(START_TIMEOUT_S, proc.kill)
        timer.start()
        try:
            url = None
            for line in proc.stdout:
                m = re.match(r"cambot (\S+) at (http://127\.0\.0\.1:\d+)/", line)
                if m:
                    version, url = m.groups()
                    break
            if not url:
                raise SystemExit("cambot did not start")
            app = json.loads(get(url + "/api/app", {"X-Cambot-Client": "1"})[0])
            if version != VERSION or app["version"] != VERSION:
                raise SystemExit(f"reports {version} and {app['version']}, expected {VERSION}")
            if not app["discovery"]:
                raise SystemExit("mDNS discovery is not available: zeroconf is missing")
            static = files_in(PACKAGE / "static")
            for path in static:
                name = path.relative_to(PACKAGE / "static").as_posix()
                # static/x is served at /static/x, and static/setup/x at /setup/x.
                route = f"/{name}" if "/" in name else f"/static/{name}"
                body, ctype = get(url + route)
                if body != path.read_bytes():
                    raise SystemExit(f"{route} differs from the source file")
                if path.suffix == ".js" and "javascript" not in ctype:
                    raise SystemExit(f"{route} is served as {ctype}; browsers refuse it")
            if get(url + "/")[0] != (PACKAGE / "static" / "index.html").read_bytes():
                raise SystemExit("/ is not index.html")
            print(f"ok {' '.join(command)}: cambot {version}, {len(static)} static files")
        finally:
            timer.cancel()
            if os.name == "nt":  # the launcher .exe starts python as a child
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)], capture_output=True)
            else:
                proc.terminate()
            proc.wait(timeout=15)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--dist", type=Path)
    ap.add_argument("--run", nargs=argparse.REMAINDER)
    args = ap.parse_args()
    if not args.dist and not args.run:
        ap.error("give --dist, --run or both")
    if args.dist:
        check_dist(args.dist)
    if args.run:
        check_run(args.run)
    return 0


if __name__ == "__main__":
    sys.exit(main())
