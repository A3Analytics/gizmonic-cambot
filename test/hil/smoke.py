#!/usr/bin/env python3
"""Live smoke test: can this camera record, list, show a picture and play a clip?

    CAMBOT_TOKEN=... python test/hil/smoke.py --host 192.168.1.20 \\
        --commit 04fbddf

Run it on the exact build a firmware or Timeline pull request would merge, and
paste its summary there. It takes about three minutes and only reads from the
camera. It needs an API token (CAMBOT_TOKEN or --token-file), never printed.

Exit status: 0 everything passed; 1 a check failed; 2 it could not run in full
(no card, no token, card too empty, wrong build). 2 is not a pass.

A 200 is not enough for a pass: each picture must also be from the time asked
for, shown by X-Cambot-Time or by the time seed_card.py put in the picture. The
card must be well filled too, because lookups that work on an empty card have
failed on a full one. Standard library only, so it runs on any bench machine.
"""

from __future__ import annotations

import argparse
import json
import os
import statistics
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

TIMEOUT_S = 45
FULL_HOURS = 15          # 15 full hours are 900 index files
TOLERANCE_S = 3          # recorded several times a second, so a picture this near exists
OLD_TOLERANCE_S = 10     # older footage may have short gaps; the fault was hours or days off
OLD_HOURS = (1, 3, 6, 10, 14)
SLOW_S = 10              # a picture that takes longer fails
MIN_FRAMES = 120         # recorded in a minute; test cameras have done 150 to 220
KEPT = 0.8               # share of the quiet rate still recorded under load
PRIVACY = {"clear", "masked", "whole", "off"}
TAG = b"cambot-seed "


def iso(ts: float) -> str:
    return datetime.fromtimestamp(ts, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def unix(text: str) -> float:
    return datetime.fromisoformat(text.replace("Z", "+00:00")).timestamp()


def is_jpeg(body: bytes) -> bool:
    return len(body) > 100 and body[:3] == b"\xff\xd8\xff" and body[-2:] == b"\xff\xd9"


def split_jpegs(stream: bytes) -> list[bytes]:
    """The pictures in clip.mjpg: back to back, or with boundaries between."""
    out, at = [], 0
    while (start := stream.find(b"\xff\xd8\xff", at)) >= 0:
        end = stream.find(b"\xff\xd9", start)
        if end < 0:
            out.append(stream[start:])  # cut short; is_jpeg() rejects it
            break
        at = end + 2
        out.append(stream[start:at])
    return out


def seeded_time(jpeg: bytes) -> float | None:
    at = jpeg.find(TAG, 0, 400)
    try:
        return unix(jpeg[at + len(TAG):at + len(TAG) + 20].decode()) if at >= 0 else None
    except ValueError:
        return None


@dataclass
class Reply:
    status: int              # 0: no answer
    headers: dict
    body: bytes
    seconds: float

    def json(self):
        try:
            return json.loads(self.body)
        except ValueError:
            return None


class Camera:
    def __init__(self, host: str, token: str) -> None:
        self.base, self._token = "http://" + host, token

    def get(self, path: str, auth: bool = True) -> Reply:
        req = urllib.request.Request(self.base + path)
        if auth:
            req.add_header("Authorization", "Bearer " + self._token)
        started = time.monotonic()

        def reply(status, headers=(), body=b""):
            return Reply(status, {k.lower(): v for k, v in headers}, body, time.monotonic() - started)

        try:
            with urllib.request.urlopen(req, timeout=TIMEOUT_S) as resp:
                return reply(resp.status, resp.headers.items(), resp.read())
        except urllib.error.HTTPError as err:
            return reply(err.code, err.headers.items(), err.read())
        except Exception as err:  # refused, timed out or cut off: the camera did not answer
            return reply(0, (), type(err).__name__.encode())


class CannotRun(Exception):
    """The test could not be carried out, which is not a pass."""


@dataclass
class Smoke:
    camera: Camera
    commit: str = ""
    seeded: dict | None = None
    allow_small_card: bool = False
    now: object = time.time
    sleep: object = time.sleep
    say: object = print
    results: list = field(default_factory=list)  # (ok, name, detail)
    incomplete: str = ""
    hours: int = 0
    fw: str = "?"
    camera_id: str = "?"

    def check(self, ok: bool, name: str, detail: str = "") -> bool:
        self.results.append((bool(ok), name, detail))
        self.say(f"{'ok  ' if ok else 'FAIL'} {name}{': ' + detail if detail else ''}")
        return bool(ok)

    # ---- before the test ----

    def prepare(self) -> dict:
        ping = self.camera.get("/api/v1/ping", auth=False).json()
        if not ping:
            raise CannotRun("the camera does not answer")
        self.fw, self.camera_id = ping.get("fw", "?"), ping.get("id", "?")
        self.say(f"camera {self.camera_id}, firmware {self.fw}")
        if self.commit and not (self.fw and (self.commit.startswith(self.fw) or self.fw.startswith(self.commit))):
            raise CannotRun(f"the camera runs {self.fw}, not {self.commit}")
        reply = self.camera.get("/api/v1/health")
        if reply.status == 401:
            raise CannotRun("the camera refused the token")
        health = reply.json()
        if not health:
            raise CannotRun(f"no health report (HTTP {reply.status})")
        if not health["sd"]["ok"]:
            raise CannotRun("the camera has no working SD card")
        if not health["time_synced"]:
            raise CannotRun("the camera's clock is not set")
        hours = health.get("hours_kept") or 0
        if not self.seeded and hours < FULL_HOURS:
            self.incomplete = f"the card holds {hours} hours of video; {FULL_HOURS} are needed, or fill it with seed_card.py"
            if not self.allow_small_card:
                raise CannotRun(self.incomplete)
        self.hours = hours
        return health

    # ---- checks ----

    def live_view(self) -> None:
        reply = self.camera.get("/api/v1/frame.jpg")
        self.check(reply.status == 200 and is_jpeg(reply.body) and reply.headers.get("x-cambot-privacy") in PRIVACY,
                   "live picture", f"HTTP {reply.status}, {len(reply.body)} bytes, {reply.seconds:.1f} s")

    def needs_token(self) -> None:
        paths = ("frame.jpg", "frame/-1m", "clip.mjpg?from=-1m&to=-50s", "recordings?from=-5m&to=now")
        got = [self.camera.get("/api/v1/" + path, auth=False).status for path in paths]
        self.check(got == [401] * len(paths), "pictures and recordings need a token", f"HTTP {got}")

    def wait_until(self, ts: float) -> None:
        while (left := ts - self.now()) > 0:
            self.sleep(min(left, 5))

    def frames_in(self, minute: float) -> int:
        rows = self.camera.get(f"/api/v1/recordings?from={iso(minute)}&to={iso(minute + 59)}").json()
        if not isinstance(rows, list):
            return 0
        return sum(row["frames"] for row in rows if unix(row["minute"]) == minute)

    def picture(self, when: float, expect: float, within: float) -> tuple[str, bytes, float]:
        """One recorded picture: ("" or what is wrong, its bytes, seconds)."""
        reply = self.camera.get("/api/v1/frame/" + iso(when))
        wrong = []
        if reply.status != 200:
            why = reply.body[:60].decode("utf8", "replace").strip()
            return f"HTTP {reply.status or 'no answer'} {why}", b"", reply.seconds
        if not is_jpeg(reply.body):
            wrong.append("not a whole JPEG")
        if reply.headers.get("x-cambot-privacy") not in PRIVACY:
            wrong.append("no X-Cambot-Privacy")
        if reply.seconds > SLOW_S:
            wrong.append(f"took {reply.seconds:.0f} s")
        times = [seeded_time(reply.body)]
        try:
            header = reply.headers.get("x-cambot-time")
            times.append(unix(header) if header else None)
        except ValueError:
            wrong.append("bad X-Cambot-Time")
        times = [t for t in times if t is not None]
        if not times:
            wrong.append("nothing says when it was taken")
        wrong += [f"taken {iso(t)}, {abs(t - expect):.0f} s off" for t in times if abs(t - expect) > within]
        return ", ".join(wrong), reply.body, reply.seconds

    def pictures(self, label: str, wanted: list[tuple[float, float, float]]) -> None:
        """Fetch pictures for (time asked, time expected, seconds allowed)."""
        bodies, took, failures = [], [], []
        for when, expect, within in wanted:
            wrong, body, seconds = self.picture(when, expect, within)
            took.append(seconds)
            if wrong:
                failures.append(f"{iso(when)} {wrong}")
            if body:
                bodies.append(body)
        for line in failures:
            self.say("       " + line)
        self.check(not failures, label, f"{len(wanted) - len(failures)} of {len(wanted)} right, "
                                        f"median {statistics.median(took):.1f} s")
        if len(bodies) > 1:
            self.check(len(set(bodies)) == len(bodies), f"{label} are different pictures",
                       f"{len(set(bodies))} of {len(bodies)} differ")

    def seeded_wanted(self) -> list[tuple[float, float, float]]:
        first, end, step = unix(self.seeded["first"]), unix(self.seeded["end"]), self.seeded["step_s"]
        wanted = []
        for share in (0, 0.25, 0.5, 0.75, 1):
            at = first + (end - first - step) * share
            at -= (at - first) % step
            wanted.append((at + (2 if share < 1 else 0), at, 0))
        return wanted

    def no_picture(self) -> None:
        reply = self.camera.get("/api/v1/frame/2020-01-01T00:00:00Z")
        self.check(reply.status == 404, "a time with no footage answers 404", f"HTTP {reply.status}")

    def clip(self, label: str, start: float, end: float, least: int, times: list[float] | None = None) -> None:
        reply = self.camera.get(f"/api/v1/clip.mjpg?from={iso(start)}&to={iso(end)}")
        frames = split_jpegs(reply.body) if reply.status == 200 else []
        ok = len(frames) >= least and all(map(is_jpeg, frames))
        if times is not None:
            got = [seeded_time(f) for f in frames]
            # Turned or masked pictures are encoded again, without the comment.
            ok = ok and (got == times or (not any(got) and len(got) == len(times)))
        self.check(ok, label, f"HTTP {reply.status or 'no answer'}, {len(frames)} pictures, "
                              f"at least {least} expected, {reply.seconds:.1f} s")

    # ---- the run ----

    def run(self) -> int:
        try:
            health = self.prepare()
        except CannotRun as why:
            self.incomplete = str(why)
            self.say(f"CANNOT RUN: {why}")
            return 2
        self.live_view()
        self.needs_token()

        # One whole minute left alone, then one under load.
        quiet = (self.now() // 60 + 1) * 60
        self.say(f"recording the quiet minute {iso(quiet)}; about 2.5 minutes left")
        self.wait_until(quiet + 62)
        before = self.frames_in(quiet)
        self.check(before >= MIN_FRAMES, "records at the usual rate", f"{before} pictures in a minute")

        fresh = [(quiet + s, quiet + s, TOLERANCE_S) for s in (3, 17, 31, 45, 57)]
        self.pictures("pictures just recorded", fresh)
        if self.seeded:
            self.pictures("old pictures", self.seeded_wanted())
        else:
            old = [quiet - h * 3600 + 30 for h in OLD_HOURS if h < self.hours]
            if old:
                self.pictures("old pictures", [(t, t, OLD_TOLERANCE_S) for t in old])
                self.clip("old clip", old[-1], old[-1] + 9, max(1, before // 12))
        self.no_picture()
        self.clip("clip just recorded", quiet + 20, quiet + 29, max(1, before // 12))
        if self.seeded:
            first, step = unix(self.seeded["first"]), self.seeded["step_s"]
            times = [first + t for t in range(0, 120, step)]
            self.clip("old clip", first, first + 119, len(times), times)

        # Keep asking until a whole minute has passed under load.
        busy = quiet + 60
        if self.now() > busy + 30:
            busy = (self.now() // 60) * 60
        asked = 0
        while self.now() < busy + 60:
            self.camera.get("/api/v1/frame/" + iso(quiet + asked * 7 % 60))
            asked += 1
            self.sleep(0.5)
        self.wait_until(busy + 62)
        after = self.frames_in(busy)
        self.check(after >= max(MIN_FRAMES, before * KEPT), "keeps recording while answering",
                   f"{after} pictures in a minute, {before} when quiet")

        end = self.camera.get("/api/v1/health").json() or {}
        self.check(end.get("uptime_s", -1) > health["uptime_s"], "did not restart", f"up {end.get('uptime_s')} s")
        self.check(end.get("recording") is True and end.get("sd", {}).get("ok") is True, "still healthy",
                   f"problems {end.get('problems')}")
        if any(not ok for ok, _, _ in self.results):
            return 1
        return 2 if self.incomplete else 0

    def summary(self, status: int) -> str:
        word = {0: "PASSED", 1: "FAILED", 2: "INCOMPLETE, not a pass"}[status]
        lines = [f"### Camera smoke test: {word}", "",
                 f"Firmware `{self.fw}` on `{self.camera_id}`, {iso(self.now())}."]
        if self.incomplete:
            lines.append(f"Not covered: {self.incomplete}.")
        if self.results:
            lines += ["", "| Check | Result | Detail |", "|---|---|---|"]
            lines += [f"| {name} | {'ok' if ok else '**FAIL**'} | {detail} |" for ok, name, detail in self.results]
        return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host", default=os.environ.get("CAMBOT_HOST", ""), help="the camera's address")
    parser.add_argument("--token-file", type=Path, help="file holding the API token (else CAMBOT_TOKEN)")
    parser.add_argument("--commit", default="", help="stop unless the camera runs this commit or release")
    parser.add_argument("--seeded", type=Path, help="manifest from seed_card.py, if it filled this card")
    parser.add_argument("--allow-small-card", action="store_true",
                        help="run on a nearly empty card; the result is then at best incomplete")
    args = parser.parse_args(argv)
    token = args.token_file.read_text().strip() if args.token_file else os.environ.get("CAMBOT_TOKEN", "")
    if not args.host or not token:
        print("CANNOT RUN: give --host and a token (CAMBOT_TOKEN or --token-file)")
        return 2
    seeded = json.loads(args.seeded.read_text()) if args.seeded else None
    smoke = Smoke(Camera(args.host, token), args.commit, seeded, args.allow_small_card)
    status = smoke.run()
    print("\n" + smoke.summary(status))
    return status


if __name__ == "__main__":
    sys.exit(main())
