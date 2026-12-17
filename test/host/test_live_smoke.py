"""The live smoke test and the card filler (test/hil), without a camera: the
smoke test must fail in the ways a real camera has failed."""

from __future__ import annotations

import json
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit

import pytest

pytest.importorskip("PIL")
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "hil"))
import seed_card  # noqa: E402
import smoke  # noqa: E402

from host.cambot_store.format import Card  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
START = smoke.unix("2026-12-14T20:00:20Z")
END = datetime(2026, 12, 13, 20, tzinfo=timezone.utc)
FIRST = smoke.unix("2026-12-13T04:00:00Z")
SEEDED = {"first": "2026-12-13T04:00:00Z", "end": "2026-12-13T20:00:00Z", "step_s": 15, "index_files": 960}


class FakeCamera:
    """Answers as a camera that records three pictures a second, on its own clock."""

    def __init__(self, **faults):
        self.t = START
        self.faults = faults
        self.asked = 0

    def now(self):
        return self.t

    def sleep(self, seconds):
        self.t += seconds

    def get(self, path, auth=True):
        seconds = 0.2
        status, headers, body = self.answer(urlsplit(path), auth)
        if "/frame/" in path and auth:
            seconds = self.faults.get("slow", 1.0)
        self.t += seconds
        return smoke.Reply(status, headers, body, seconds)

    def health(self):
        up = self.t - START + 500
        if self.faults.get("restarts") and self.t > START + 100:
            up = 5
        return {"sd": {"ok": not self.faults.get("no_card")}, "time_synced": True, "recording": True,
                "hours_kept": self.faults.get("hours", 20), "uptime_s": int(up), "problems": []}

    def jpeg(self, t):
        if FIRST <= t < END.timestamp():
            return seed_card.picture(datetime.fromtimestamp(t, timezone.utc))
        return b"\xff\xd8\xff\xe0" + f"picture {t:.0f} ".encode() * 10 + b"\xff\xd9"

    def answer(self, url, auth):
        as_json = lambda data: (200, {}, json.dumps(data).encode())  # noqa: E731
        query = {k: v[0] for k, v in parse_qs(url.query).items()}
        if url.path == "/api/v1/ping":
            return as_json({"id": "cambot-f00d", "fw": "abc1234"})
        if not auth and not self.faults.get("open"):
            return 401, {}, b"unauthorized\n"
        if url.path == "/api/v1/health":
            return as_json(self.health())
        if url.path == "/api/v1/frame.jpg":
            return 200, {"x-cambot-privacy": "clear"}, self.jpeg(self.t)
        if url.path == "/api/v1/recordings" and auth:
            minute = smoke.unix(query["from"])
            frames = 220
            if self.faults.get("starves") and minute > START + 60:
                frames = 50
            return as_json([{"minute": smoke.iso(minute), "frames": frames}])
        if url.path == "/api/v1/clip.mjpg" and auth:
            start, end = smoke.unix(query["from"]), smoke.unix(query["to"])
            step = 15 if start < END.timestamp() else 1
            times = [start + i * step for i in range(int(end - start) // step + 1) for _ in range(3 if step == 1 else 1)]
            return 200, {}, b"" if self.faults.get("empty_clip") else b"".join(map(self.jpeg, times))
        if url.path.startswith("/api/v1/frame/") and auth:
            return self.frame(smoke.unix(unquote(url.path.rsplit("/", 1)[1])))
        return 401, {}, b""

    def frame(self, when):
        self.asked += 1
        wrong_day = self.faults.get("wrong_day")
        if when < FIRST and not wrong_day:
            return 404, {}, b"no picture\n"
        if self.faults.get("mostly_404") and self.asked % 10:
            return 404, {}, b"Nothing matches the given URI"
        taken = when - (when - FIRST) % 15 if when < END.timestamp() else when
        if wrong_day:
            taken = FIRST + 60
        headers = {"x-cambot-privacy": "clear", "x-cambot-time": smoke.iso(taken)}
        if self.faults.get("no_time"):
            del headers["x-cambot-time"]
        return 200, headers, self.jpeg(taken)


def run(seeded=SEEDED, commit="", small=False, **faults):
    cam = FakeCamera(**faults)
    test = smoke.Smoke(cam, commit, seeded, small, now=cam.now, sleep=cam.sleep, say=lambda line: None)
    status = test.run()
    return status, [name for ok, name, _ in test.results if not ok], test


def test_a_good_camera_passes():
    status, failed, test = run()
    assert (status, failed) == (0, [])
    assert "PASSED" in test.summary(status) and "`abc1234`" in test.summary(status)


@pytest.mark.parametrize("fault, check", [
    ({"mostly_404": True}, "pictures just recorded"),       # cambot-c7e8, 14 Dec 2026
    ({"wrong_day": True}, "pictures just recorded"),        # the same fault, when it answered 200
    ({"wrong_day": True}, "old pictures"),
    ({"wrong_day": True, "seeded": None}, "old pictures"),
    ({"empty_clip": True, "seeded": None}, "old clip"),
    ({"wrong_day": True}, "a time with no footage answers 404"),
    ({"wrong_day": True, "no_time": True}, "pictures just recorded"),
    ({"no_time": True}, "pictures just recorded"),
    ({"slow": 18}, "pictures just recorded"),
    ({"empty_clip": True}, "clip just recorded"),
    ({"empty_clip": True}, "old clip"),
    ({"starves": True}, "keeps recording while answering"),
    ({"restarts": True}, "did not restart"),
    ({"open": True}, "pictures and recordings need a token"),
])
def test_a_faulty_camera_fails(fault, check):
    fault = dict(fault)
    status, failed, test = run(fault.pop("seeded", SEEDED), **fault)
    assert status == 1 and check in failed
    assert "FAILED" in test.summary(status)


def test_what_cannot_be_tested_is_never_a_pass():
    assert run(no_card=True)[0] == 2
    assert run(commit="def5678")[0] == 2
    assert run(commit="abc1234567890")[0] == 0  # the full hash of the same build
    assert run(seeded=None, hours=3)[0] == 2
    status, failed, test = run(seeded=None, hours=3, small=True)
    assert (status, failed) == (2, []) and "not a pass" in test.summary(status)
    assert run(seeded=None, hours=20)[0] == 0  # old pictures from the camera's own footage
    assert smoke.main(["--host", ""]) == 2


def test_no_answer_is_a_failure_not_a_crash():
    reply = smoke.Camera("127.0.0.1:9", "secret").get("/api/v1/ping")
    assert reply.status == 0 and reply.json() is None


@pytest.fixture
def card(tmp_path):
    root = tmp_path / "card"
    root.mkdir()
    return root


def test_seeded_card_reads_back(card, tmp_path):
    manifest = tmp_path / "seed.json"
    args = [str(card), "--manifest", str(manifest), "--hours", "2", "--end", "2026-12-13T20:00:00Z"]
    assert seed_card.main(args) == 0
    data = json.loads(manifest.read_text())
    assert data == {"first": "2026-12-13T18:00:00Z", "end": "2026-12-13T20:00:00Z", "step_s": 15, "index_files": 120}
    assert len(list(card.glob("cambot/rec/2026-12-13/1[89]/*.idx"))) == 120
    frames = Card(card).frames(END - timedelta(hours=2), END)
    assert len(frames) == 480
    assert all(smoke.is_jpeg(f.jpeg) and smoke.seeded_time(f.jpeg) == f.t.timestamp() for f in frames)
    with pytest.raises(SystemExit, match="already has footage"):
        seed_card.main(args)
    assert len(list(card.glob("cambot/rec/**/*.idx"))) == 120


def test_the_firmware_finds_the_pictures_the_smoke_test_asks_for(card, tmp_path):
    """Looks them up with the camera's own code, firmware/components/store."""
    manifest = seed_card.seed(card, END, 3, 15)
    source = tmp_path / "lookup.c"
    source.write_text("""#include <stdio.h>
#include <stdlib.h>
#include "cambot_footage.h"
int main(int argc, char **argv) {
    for (int i = 2; i < argc; i++) {
        cambot_footage_frame_t frame;
        cambot_footage_report_t report;
        if (cambot_footage_nearest(argv[1], strtoull(argv[i], NULL, 10) * 1000, CAMBOT_FOOTAGE_NEAREST_MS, &frame,
                                   &report) != CAMBOT_FOOTAGE_FOUND) return 1;
        printf("%llu\\n", (unsigned long long)(frame.t_ms / 1000));
    }
    return 0;
}
""")
    store = ROOT / "firmware/components/store"
    subprocess.run(["cc", "-std=c11", "-I", store / "include", source, store / "footage.c", store / "idx.c",
                    "-o", tmp_path / "lookup"], check=True)
    wanted = smoke.Smoke(None, seeded=manifest).seeded_wanted()
    # A relative path: the firmware allows 160 characters, less than some temporary folders.
    out = subprocess.run([tmp_path / "lookup", "cambot/rec", *(str(int(when)) for when, _, _ in wanted)],
                         cwd=card, check=True, capture_output=True, text=True).stdout
    assert [int(line) for line in out.split()] == [int(expect) for _, expect, _ in wanted]
