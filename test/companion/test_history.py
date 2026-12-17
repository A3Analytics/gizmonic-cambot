"""Index history sync (A-12) and the Timeline routes (A-9), against a fake
camera with recordings and index pages (fake_history_camera.py)."""

from __future__ import annotations

import http.client
import json
import sqlite3
import sys
import threading
import time
import urllib.error
import urllib.request
from datetime import datetime
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))
import fake_history_camera as fake  # noqa: E402

from cambot import camera, sync  # noqa: E402
from cambot.history import History, iso, noul_scores, parse_record  # noqa: E402
from cambot.server import make_server  # noqa: E402
from cambot.store import Camera, CameraStore  # noqa: E402
from cambot.sync import Syncer  # noqa: E402

CAM = fake.CAMERA_ID
HOUR = 3600


@pytest.fixture
def cam_srv():
    fake.reset()
    srv = fake.start()
    yield srv
    srv.shutdown()
    srv.server_close()


@pytest.fixture
def store(tmp_path, cam_srv):
    st = CameraStore(tmp_path)
    st.save(Camera(CAM, f"127.0.0.1:{cam_srv.server_address[1]}", "Bench", "t"), fake.TOKEN)
    return st


@pytest.fixture
def hist(tmp_path):
    h = History(tmp_path / "history.sqlite")
    yield h
    h.close()


def syncer(store, hist, **kw):
    kw.setdefault("page_pause", 0)
    return Syncer(store, hist, **kw)


def mcp_cursors():
    return [what.split(" ", 1)[1] for kind, what in fake.FakeHistoryCamera.seen if kind == "MCP"]


def gets(prefix):
    return [p for kind, p in fake.FakeHistoryCamera.seen if kind == "GET" and p.startswith(prefix)]


# ---- records ---------------------------------------------------------------

def test_parse_record_keeps_timeline_fields():
    rec = parse_record(json.dumps({"t": "2026-12-14T10:00:05.000Z", "motion": 0.2, "caption": "A bench.",
                                   "watch": {"Door open?": 0.8, "bad": "x", "nested": {"score": 0.3}}}))
    assert rec["ts"] == pytest.approx(1797242405.0)
    assert rec["motion"] == 0.2 and rec["caption"] == "A bench."
    assert json.loads(rec["watch"]) == {"Door open?": 0.8, "nested": 0.3}


@pytest.mark.parametrize("line", ['{"t":"1970-01-01T00:01:00Z"}', '{"caption":"no time"}', "not json", "[1]",
                                  '{"t":"yesterday"}'])
def test_parse_record_drops_unusable(line):
    assert parse_record(line) is None


def test_noul_scores_clamps():
    assert noul_scores({"a": 1.5, "b": -1, "c": True}) == {"a": 1.0, "b": 0.0}


def test_records_kept_once(hist):
    line = json.dumps({"t": iso(time.time()), "motion": 0.1})
    assert hist.add_records(CAM, [line, line]) == 1
    assert hist.add_records(CAM, [line]) == 0
    assert hist.counts(CAM)["records"] == 1


def test_minutes_grow_not_shrink(hist):
    m = iso(time.time() // 60 * 60)
    hist.add_minutes(CAM, [{"minute": m, "frames": 10}])
    hist.add_minutes(CAM, [{"minute": m, "frames": 300}, {"minute": m, "frames": 5}, {"minute": "bad"}])
    assert [r["frames"] for r in hist.minutes(CAM, 0, time.time() + 60)] == [300]


def test_records_thinned_keep_captions(hist):
    now = time.time() // 60 * 60
    lines = [json.dumps({"t": iso(now - i), "motion": 0.1, "caption": "x" if i % 10 == 0 else ""})
             for i in range(300)]
    hist.add_records(CAM, lines)
    out, thinned = hist.records(CAM, now - 400, now + 1, limit=100)
    assert thinned and len(out) == 100
    assert sum(1 for r in out if r["caption"]) == 30
    assert [r["t"] for r in out] == sorted(r["t"] for r in out)


# ---- sync ------------------------------------------------------------------

def test_first_sync_copies_minutes_and_index(store, hist):
    fake.demo_day(fake.FakeHistoryCamera.history)
    s = syncer(store, hist)
    delay = None
    for _ in range(10):
        delay = s.sync_once(CAM)
        if hist.sync_state(CAM)["backfill_done"]:
            break
    state = hist.sync_state(CAM)
    assert state["backfill_done"] and state["online"] and state["time_synced"] and state["indexing"]
    assert delay == s.interval
    on_camera = sum(bytes(b).count(b"\n") for b in fake.FakeHistoryCamera.history.files.values())
    counts = hist.counts(CAM)
    assert counts["records"] == on_camera > 100
    assert counts["minutes"] == len(fake.FakeHistoryCamera.history.minutes)
    assert counts["captions"] > 0 and counts["scored"] > 0
    assert gets("/api/v1/recordings?from=-720m&to=-0s")


@pytest.mark.parametrize("last_before, first_after, files", [
    ("2026-12-14T10:30:00Z", "2026-12-14T10:40:00Z", (1, 1)),  # all in one hourly file
    ("2026-12-14T10:30:00Z", "2026-12-14T11:05:00Z", (1, 2)),  # the new records start a file
    ("2026-12-14T11:02:00Z", "2026-12-14T11:05:00Z", (2, 2)),  # the first sync ends in a second file
    ("2026-12-15T00:02:00Z", "2026-12-15T00:05:00Z", (2, 2)),  # the same across midnight UTC
])
def test_sync_is_incremental(store, hist, last_before, first_after, files):
    cam = fake.FakeHistoryCamera.history
    # Fixed times: the camera keeps one file per UTC hour, so times taken from
    # the clock would fall into one file or two depending on when this runs.
    last, after = (datetime.fromisoformat(t.replace("Z", "+00:00")).timestamp() for t in (last_before, first_after))
    for i in range(50):  # two pages, 10 s apart
        cam.add_record(last - (49 - i) * 10)
    assert len(cam.files) == files[0]
    s = syncer(store, hist)
    s.sync_once(CAM)
    assert hist.counts(CAM)["records"] == 50
    parked = hist.sync_state(CAM)["cursor"]
    newest = max(cam.files)
    assert parked == f"{newest}:{len(cam.files[newest])}"  # after the last line of the last file
    fake.FakeHistoryCamera.seen = []
    cam.add_record(after, caption="New thing.")
    cam.add_record(after + 50)
    assert len(cam.files) == files[1]
    hist.update_sync(CAM, recordings_at=time.time() - 120)
    s.sync_once(CAM)
    assert hist.counts(CAM)["records"] == 52
    # It asked once, from the parked cursor, not from the start, and only for the last few minutes.
    assert mcp_cursors() == [parked]
    assert gets("/api/v1/recordings?from=-")[0].startswith("/api/v1/recordings?from=-5m&")


def test_sync_resumes_after_restart(store, tmp_path, monkeypatch):
    cam = fake.FakeHistoryCamera.history
    now = time.time()
    for i in range(200):  # 5 pages
        cam.add_record(now - 4 * HOUR + i * 60)
    monkeypatch.setattr(sync, "PAGES_PER_PASS", 2)
    h1 = History(tmp_path / "history.sqlite")
    assert syncer(store, h1).sync_once(CAM) == sync.CATCH_UP_S  # not done: come back soon
    assert h1.counts(CAM)["records"] == 80
    cursor = h1.sync_state(CAM)["cursor"]
    h1.close()

    fake.FakeHistoryCamera.seen = []
    h2 = History(tmp_path / "history.sqlite")  # the companion restarted
    s2 = syncer(store, h2)
    s2.sync_once(CAM)
    assert mcp_cursors()[0] == cursor
    s2.sync_once(CAM)
    assert h2.sync_state(CAM)["backfill_done"]
    assert h2.counts(CAM)["records"] == 200
    h2.close()


def test_offline_camera_keeps_history(store, hist, cam_srv):
    fake.demo_day(fake.FakeHistoryCamera.history)
    s = syncer(store, hist)
    while not hist.sync_state(CAM)["backfill_done"]:
        s.sync_once(CAM)
    kept = hist.counts(CAM)["records"]
    cam_srv.shutdown()
    cam_srv.server_close()
    first = s.sync_once(CAM)
    second = s.sync_once(CAM)
    state = hist.sync_state(CAM)
    assert state["online"] is False and "did not answer" in state["last_error"]
    assert first == s.interval and second == 2 * s.interval  # backs off
    assert s.sync_once(CAM) <= s.max_backoff
    assert hist.counts(CAM)["records"] == kept


def test_indexing_off_uses_recordings_only(store, hist):
    fake.reset(indexing=False)
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 600, now)
    s = syncer(store, hist)
    assert s.sync_once(CAM) == s.interval
    state = hist.sync_state(CAM)
    assert state["indexing"] is False and state["watch"] is False and state["last_error"] == ""
    assert state["backfill_done"]  # "index page failed" with no cursor: nothing indexed yet
    assert hist.counts(CAM)["minutes"] == 10 and hist.counts(CAM)["records"] == 0
    fake.FakeHistoryCamera.seen = []
    s.sync_once(CAM)
    assert mcp_cursors() == []  # indexing off and walked: no card walk every pass


# ---- motion without indexing ------------------------------------------------

# Fixed times: motion is read by UTC hour, so times taken from the clock would
# fall into a varying number of hours.
T0 = int(datetime.fromisoformat("2026-12-14T10:00:00+00:00").timestamp())


def motions(hist):
    return {(m["t"] - T0) // 60: m["motion"] for m in hist.minutes(CAM, 0, time.time() + 9e8)}


def saved_by_old_firmware(hist, *minutes):
    hist.add_minutes(CAM, [{"minute": iso(T0 + m * 60), "frames": 200} for m in minutes])


def motion_hours():
    return [p.split("from=")[1][:13] for p in gets("/api/v1/recordings/motion")]


def test_motion_comes_with_recordings_while_indexing_is_off(store, hist):
    fake.reset(indexing=False)
    now = time.time() // 60 * 60
    cam = fake.FakeHistoryCamera.history
    cam.record_minutes(now - 300, now)
    cam.motion[now - 180] = 0.004
    syncer(store, hist).sync_once(CAM)
    got = {m["t"]: m["motion"] for m in hist.minutes(CAM, now - 300, now)}
    assert got[now - 180] == 0.004 and got[now - 240] == 0.001 and len(got) == 5
    assert hist.counts(CAM)["records"] == 0 and hist.sync_state(CAM)["motion_api"] is True
    assert motion_hours() == []  # nothing missing, so the card is not read


def test_old_firmware_then_update_fills_in_saved_minutes(store, hist):
    cam = fake.FakeHistoryCamera.history
    saved_by_old_firmware(hist, 5, 6, 70, 130)
    for m, level in ((5, 0.004), (6, 0.001), (70, 0.2), (130, 0.0)):
        cam.record_minutes(T0 + m * 60, T0 + m * 60 + 1, motion=level)
    fake.FakeHistoryCamera.has_motion = False
    s = syncer(store, hist)
    for _ in range(2):
        assert s.sync_once(CAM) == s.interval  # no hurry: one small question a pass
    state = hist.sync_state(CAM)
    assert state["motion_api"] is False and state["last_error"] == ""
    assert set(motions(hist).values()) == {None}  # not known, never 0
    # The camera is updated and restarts: its RAM is empty, the card is not.
    fake.FakeHistoryCamera.has_motion = True
    cam.booted = time.time() + HOUR
    fake.FakeHistoryCamera.seen = []
    assert [s.sync_once(CAM) for _ in range(3)] == [s.catch_up, s.catch_up, s.interval]
    assert motion_hours() == ["2026-12-14T12", "2026-12-14T11", "2026-12-14T10"]  # newest first, one a pass
    assert motions(hist) == {5: 0.004, 6: 0.001, 70: 0.2, 130: 0.0}
    assert hist.sync_state(CAM)["motion_api"] is True
    s.sync_once(CAM)
    assert len(motion_hours()) == 3  # done: not asked again


def test_motion_of_video_gone_from_the_card(store, hist):
    saved_by_old_firmware(hist, 5, 6)
    fake.FakeHistoryCamera.history.record_minutes(T0 + 360, T0 + 361, motion=0.01)
    s = syncer(store, hist)
    s.sync_once(CAM)
    s.sync_once(CAM)
    rows = hist.minutes(CAM, T0, T0 + HOUR)
    assert [(r["motion"], r["motion_checked"]) for r in rows] == [(None, True), (0.01, False)]
    assert len(motion_hours()) == 1


def test_unreadable_motion_is_retried_then_left_and_blocks_nothing(store, hist):
    cam = fake.FakeHistoryCamera.history
    saved_by_old_firmware(hist, 5, 65, 66)
    cam.record_minutes(T0 + 300, T0 + 301, motion=0.005)
    cam.record_minutes(T0 + 65 * 60, T0 + 67 * 60, motion=0.006)
    fake.FakeHistoryCamera.unreadable = {T0 + 65 * 60}
    s = syncer(store, hist)
    for _ in range(6):
        s.sync_once(CAM)
    assert motion_hours() == ["2026-12-14T11"] * sync.MOTION_TRIES + ["2026-12-14T10"]
    assert motions(hist) == {5: 0.005, 65: None, 66: 0.006}
    assert not hist.minutes(CAM, T0 + 65 * 60, T0 + 66 * 60)[0]["motion_checked"]  # not called gone
    fake.FakeHistoryCamera.unreadable = set()
    syncer(store, hist).sync_once(CAM)  # the companion restarted
    assert motions(hist)[65] == 0.006


def test_failing_card_does_not_mark_motion_as_gone(store, hist):
    saved_by_old_firmware(hist, 5)
    fake.FakeHistoryCamera.history.record_minutes(T0 + 300, T0 + 301)
    fake.FakeHistoryCamera.card_fails = True
    assert syncer(store, hist).sync_once(CAM) == sync.INTERVAL_S
    assert hist.hours_without_motion(CAM, time.time()) == [T0] and hist.sync_state(CAM)["last_error"] == ""


def test_slow_motion_reads_do_not_hold_up_captions(store, hist, monkeypatch):
    real = sync._get_json
    monkeypatch.setattr(sync, "_get_json", lambda host, token, path, timeout=8.0:
                        real(host, token, path, 0.1 if "/motion" in path else timeout))
    fake.FakeHistoryCamera.motion_hangs = True
    cam = fake.FakeHistoryCamera.history
    saved_by_old_firmware(hist, 5, 65)
    s = syncer(store, hist)
    for i in range(8):
        cam.add_record(T0 + i * 60, caption=f"Caption {i}.")
        assert s.sync_once(CAM) == s.interval  # never backs off
        state = hist.sync_state(CAM)
        assert state["online"] is True and state["last_error"] == "" and state["last_ok"]
        assert hist.counts(CAM)["captions"] == i + 1
    assert len(motion_hours()) == 2 * sync.MOTION_TRIES  # then the hours are left alone
    assert len(hist.hours_without_motion(CAM, time.time())) == 2  # and not called gone


def test_minute_of_a_restart_is_read_from_the_card_once_it_is_over(store, hist, monkeypatch):
    cam = fake.FakeHistoryCamera.history
    minute = int(time.time()) // 60 * 60 - 600
    cam.record_minutes(minute, minute + 120, motion=0.004)
    cam.motion[minute] = 0.2  # the peak was before the restart
    fake.FakeHistoryCamera.first_minute = minute
    s = syncer(store, hist)
    monkeypatch.setattr(sync, "MOTION_SETTLE_S", 3600.0)  # as if it were still being written
    s.sync_once(CAM)
    assert [r["motion"] for r in hist.minutes(CAM, minute, minute + 120)] == [None, 0.004]
    assert motion_hours() == []
    monkeypatch.setattr(sync, "MOTION_SETTLE_S", 180.0)
    s.sync_once(CAM)
    assert [r["motion"] for r in hist.minutes(CAM, minute, minute + 120)] == [0.2, 0.004]


def test_motion_grows_and_is_not_lost_to_old_firmware(hist):
    def add(**row):
        hist.add_minutes(CAM, [{"minute": iso(T0), "frames": 10, **row}])
        return hist.minutes(CAM, T0, T0 + 60)[0]["motion"]
    assert add() is None
    assert [add(motion_max=v) for v in ("x", True, -1, 2, None, float("nan"))] == [None] * 6
    assert add(motion_max=0) == 0
    assert add(motion_max=0.004) == 0.004
    assert add(motion_max=0.002) == 0.004  # after a restart the camera counts the minute afresh
    assert add() == 0.004


def test_history_from_before_motion_is_kept(tmp_path):
    path = tmp_path / "history.sqlite"
    db = sqlite3.connect(path)
    db.executescript("""
        CREATE TABLE minutes (camera_id TEXT NOT NULL, minute INTEGER NOT NULL, frames INTEGER NOT NULL,
                              PRIMARY KEY (camera_id, minute));
        CREATE TABLE sync (camera_id TEXT PRIMARY KEY, cursor TEXT NOT NULL DEFAULT '',
            backfill_done INTEGER NOT NULL DEFAULT 0, recordings_at REAL, index_at REAL, last_try REAL,
            last_ok REAL, last_error TEXT NOT NULL DEFAULT '', online INTEGER, time_synced INTEGER,
            indexing INTEGER, watch INTEGER, recording INTEGER, hours_kept INTEGER,
            index_api TEXT NOT NULL DEFAULT '');
        PRAGMA user_version=1;""")
    db.execute("INSERT INTO minutes VALUES (?, ?, 200)", (CAM, T0))
    db.execute("INSERT INTO sync(camera_id, cursor) VALUES (?, 'kept')", (CAM,))
    db.commit()
    db.close()
    for _ in range(2):  # opening it again changes nothing
        h = History(path)
        assert h.minutes(CAM, T0, T0 + 60) == [{"t": T0, "frames": 200, "motion": None, "motion_checked": False}]
        assert h.hours_without_motion(CAM, time.time()) == [T0] and h.sync_state(CAM)["cursor"] == "kept"
        h.close()


@pytest.mark.parametrize("has_health", [True, False])
@pytest.mark.parametrize("setting", [True, False, None])
def test_face_mask_setting_reaches_the_timeline(companion, has_health, setting):
    fake.FakeHistoryCamera.has_health = has_health
    fake.FakeHistoryCamera.face_mask = setting
    synced(companion)
    _, body, _ = call(companion, f"/api/cameras/{CAM}/timeline?from={T0}&to={T0 + 60}")
    assert json.loads(body)["sync"]["face_mask"] is setting
    _, body, _ = call(companion, "/", client=False)
    assert b"Clips are face-masked" not in body


def test_clock_not_synced_skips_recordings(store, hist):
    fake.reset(time_synced=False)
    fake.FakeHistoryCamera.history.record_minutes(time.time() - 600, time.time())
    syncer(store, hist).sync_once(CAM)
    assert hist.sync_state(CAM)["time_synced"] is False
    assert gets("/api/v1/recordings") == []
    assert hist.counts(CAM)["minutes"] == 0


def test_older_firmware_routes(store, hist):
    cam = fake.FakeHistoryCamera.history
    cam.add_record(time.time() - 30, caption="Latest.")
    fake.FakeHistoryCamera.has_health = False
    fake.FakeHistoryCamera.has_mcp_pages = False
    s = syncer(store, hist)
    s.sync_once(CAM)
    state = hist.sync_state(CAM)
    assert state["indexing"] is True and state["index_api"] == "latest"
    assert gets("/api/v1/status") and gets("/api/v1/index/latest")
    assert hist.counts(CAM)["records"] == 1


def test_bad_cursor_walks_again(store, hist):
    fake.FakeHistoryCamera.history.add_record(time.time() - 30)
    hist.update_sync(CAM, cursor="not-a-cursor", backfill_done=1)
    s = syncer(store, hist)
    for _ in range(sync.CURSOR_RESET_AFTER):
        s.sync_once(CAM)
    assert hist.sync_state(CAM)["cursor"] == "" and not hist.sync_state(CAM)["backfill_done"]
    s.sync_once(CAM)
    assert hist.counts(CAM)["records"] == 1


def test_revoked_token(store, hist):
    store.save(store.get(CAM), "cbt_" + "0" * 32)
    s = syncer(store, hist)
    assert s.sync_once(CAM) == s.max_backoff
    assert "token" in hist.sync_state(CAM)["last_error"]


def test_password_saved_by_old_companion_is_not_used(store, hist):
    store.save(store.get(CAM), "a-camera-password")
    syncer(store, hist).sync_once(CAM)
    assert fake.FakeHistoryCamera.seen == []
    assert "token" in hist.sync_state(CAM)["last_error"]


def test_workers_follow_saved_cameras(store, hist):
    fake.FakeHistoryCamera.history.add_record(time.time() - 30)
    s = syncer(store, hist, interval=0.2)
    s.start(reconcile_every=0.05)
    try:
        deadline = time.time() + 5
        while hist.counts(CAM)["records"] == 0 and time.time() < deadline:
            time.sleep(0.05)
        assert hist.counts(CAM)["records"] == 1
        assert s.nudge(CAM)
        store.remove(CAM)
        s.reconcile()
        assert not s.nudge(CAM)
    finally:
        s.stop()


# ---- server routes ---------------------------------------------------------

@pytest.fixture
def companion(store):
    srv = make_server(0, store)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    yield srv
    srv.shutdown()
    srv.server_close()


def call(srv, path, method="GET", body=None, client=True, host=None):
    port = srv.server_address[1]
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method,
                                 data=json.dumps(body).encode() if body is not None else None)
    if client:
        req.add_header("X-Cambot-Client", "1")
    if body is not None:
        req.add_header("Content-Type", "application/json")
    if host:
        req.add_header("Host", host)
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:
            return resp.status, resp.read(), resp.headers
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read(), exc.headers


def synced(companion):
    s = Syncer(companion.store, companion.history, page_pause=0)
    while not companion.history.sync_state(CAM)["backfill_done"]:
        s.sync_once(CAM)


def test_timeline_route(companion):
    fake.demo_day(fake.FakeHistoryCamera.history)
    synced(companion)
    now = time.time()
    status, body, _ = call(companion, f"/api/cameras/{CAM}/timeline?from={now - 6 * HOUR}&to={now + 60}")
    assert status == 200
    data = json.loads(body)
    assert data["minutes"] and data["records"] and not data["thinned"]
    assert data["sync"]["indexing"] is True and data["sync"]["caught_up"] is True
    assert data["sync"]["online"] is True and data["sync"]["error"] == ""
    first = data["records"][0]
    assert set(first) >= {"t", "motion", "caption", "nouls"}
    assert any(r["nouls"] for r in data["records"]) and any(r["caption"] for r in data["records"])
    assert data["history"]["records"] == len(data["records"])
    assert data["minutes"][0] == {"t": data["minutes"][0]["t"], "frames": 300,
                                  "motion": data["minutes"][0]["motion"], "motion_checked": False}
    assert all(m["motion"] >= 0.001 for m in data["minutes"])


def test_timeline_route_empty_and_errors(companion):
    now = int(time.time())
    status, body, _ = call(companion, f"/api/cameras/{CAM}/timeline?from={now - HOUR}&to={now}")
    data = json.loads(body)
    assert status == 200 and data["minutes"] == [] and data["records"] == []
    assert data["sync"]["last_try"] is None  # never synced: the UI says so
    for query in ("", f"from={now}&to={now - 1}", "from=x&to=y", f"from={now - 9 * 86400}&to={now}",
                  "from=nan&to=nan"):
        assert call(companion, f"/api/cameras/{CAM}/timeline?{query}")[0] == 400
    assert call(companion, f"/api/cameras/cambot-none/timeline?from=1&to=2")[0] == 404
    assert call(companion, f"/api/cameras/{CAM}/timeline?from=1&to=2", client=False)[0] == 403
    assert call(companion, f"/api/cameras/{CAM}/timeline?from=1&to=2", method="POST", body={})[0] == 405


def test_sync_now_route(companion):
    status, body, _ = call(companion, f"/api/cameras/{CAM}/sync", method="POST", body={})
    assert status == 200 and json.loads(body) == {"queued": False}  # tests run without the sync threads


def test_frame_route(companion):
    cam = fake.FakeHistoryCamera.history
    now = time.time() // 60 * 60
    cam.record_minutes(now - 300, now)
    status, body, headers = call(companion, f"/api/cameras/{CAM}/frame?t={now - 100}")
    assert status == 200 and body == fake.TINY_JPEG
    assert headers["Content-Type"] == "image/jpeg" and headers["X-Cambot-Privacy"] == "clear"
    assert headers["X-Cambot-Time"].endswith("Z")  # when the picture was taken
    assert gets("/api/v1/frame/")[-1] == f"/api/v1/frame/{iso(now - 100)}"
    status, body, _ = call(companion, f"/api/cameras/{CAM}/frame?t={now - 5 * HOUR}")
    assert status == 404 and json.loads(body)["code"] == "no_frame"
    assert call(companion, f"/api/cameras/{CAM}/frame?t=soon")[0] == 400


def test_card_failure_is_not_reported_as_no_picture(companion):
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 300, now)
    fake.FakeHistoryCamera.card_fails = True
    status, body, _ = call(companion, f"/api/cameras/{CAM}/frame?t={now - 100}")
    data = json.loads(body)
    assert status == 502 and data["code"] == "card_failed" and "SD card" in data["error"]
    status, body, _ = call(companion, clip(companion, now - 120, now - 60), client=False)
    assert status == 502 and "SD card" in json.loads(body)["error"]


def test_clip_of_an_empty_range_is_an_error_not_an_empty_stream(companion):
    now = time.time() // 60 * 60
    status, body, _ = call(companion, clip(companion, now - 9 * HOUR, now - 9 * HOUR + 60), client=False)
    assert status == 404 and "no pictures" in json.loads(body)["error"]


def test_frame_route_one_at_a_time(companion):
    lock = companion.camera_lock(CAM)
    lock.acquire()
    try:
        status, body, _ = call(companion, f"/api/cameras/{CAM}/frame?t={time.time()}")
    finally:
        lock.release()
    assert status == 409 and json.loads(body)["code"] == "busy"


def clip(companion, start, end):
    status, body, _ = call(companion, f"/api/cameras/{CAM}/clip", method="POST", body={"from": start, "to": end})
    assert status == 200, body
    url = json.loads(body)["url"]
    assert url.startswith("/clip/")
    return url


def piece(companion, start, end, **kw):
    return call(companion, f"/api/cameras/{CAM}/clip?from={start}&to={end}", **kw)


def test_clip_piece(companion):
    """The player's pieces meet without repeating a picture, and say about how
    many pictures will come."""
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 120, now)
    companion.history.add_minutes(CAM, [{"minute": iso(now - 120), "frames": 200}])
    got = []
    for at in (now - 120, now - 100, now - 80):
        status, body, headers = piece(companion, at, at + 20)
        assert status == 200 and headers["X-Cambot-Frames"] == "67"
        assert gets("/api/v1/clip.mjpg")[-1] == f"/api/v1/clip.mjpg?from={iso(at)}&to={iso(at + 19)}"
        got.append(body.count(fake.TINY_JPEG))
    assert sum(got) == 4  # the fake camera's minute, each picture once
    assert piece(companion, now - 120, now - 119)[0] == 200  # a last piece of one second
    assert gets("/api/v1/clip.mjpg")[-1].endswith(f"from={iso(now - 120)}&to={iso(now - 120)}")


def test_clip_piece_errors(companion):
    now = time.time() // 60 * 60
    for start, end in ((now, now), (now, now - 1), (now - 601, now), ("a", now), ("nan", now)):
        assert piece(companion, start, end)[0] == 400
    assert piece(companion, now - 60, now, client=False)[0] == 403
    status, body, _ = piece(companion, now - 9 * HOUR, now - 9 * HOUR + 20)
    assert status == 404 and json.loads(body)["code"] == "no_frames"
    lock = companion.camera_lock(CAM)
    with lock:
        status, body, _ = piece(companion, now - 60, now - 40)
    assert status == 409 and json.loads(body)["code"] == "busy"


def test_clip_broken_off_by_the_camera_is_not_complete(companion, monkeypatch):
    """The page must be able to tell half a clip from a whole one."""
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 120, now)

    def broken(self, query, now):
        self.send_response(200)
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        self.wfile.write(f"{len(fake.TINY_JPEG):x}\r\n".encode() + fake.TINY_JPEG + b"\r\n")
        self.close_connection = True

    monkeypatch.setattr(fake.FakeHistoryCamera, "_clip", broken)
    with pytest.raises(http.client.IncompleteRead):
        piece(companion, now - 120, now - 100)


def test_clip_download(companion):
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 120, now)
    url = clip(companion, now - 120, now - 60)
    status, body, headers = call(companion, url, client=False)  # a link cannot send the header
    assert status == 200 and body == fake.TINY_JPEG * 5  # 4 a minute, both ends included
    assert headers["Content-Disposition"].startswith(f'attachment; filename="{CAM}-')
    assert headers["Content-Disposition"].endswith('.mjpg"')


def test_clip_limits(companion):
    now = time.time()
    for body in ({"from": now, "to": now - 1}, {"from": "a", "to": "b"}, {"from": now - 601, "to": now}):
        assert call(companion, f"/api/cameras/{CAM}/clip", method="POST", body=body)[0] == 400
    assert call(companion, "/clip/" + "x" * 32, client=False)[0] == 404
    url = clip(companion, now - 60, now)
    assert call(companion, url, client=False, host="evil.example:80")[0] == 403
    companion.clip_tickets[url.rsplit("/", 1)[1]]["expires"] = 0
    assert call(companion, url, client=False)[0] == 404


def test_masking_change_shows_on_the_timeline_at_once(companion):
    def told():
        status, body, _ = call(companion, f"/api/cameras/{CAM}/timeline?from=0&to=60")
        assert status == 200
        return json.loads(body)["sync"]["face_mask"]

    assert told() is None  # no sync pass yet
    for wanted, shown in (("off", False), ("on", True)):
        status, body, _ = call(companion, f"/cam/{CAM}/api/v1/privacy", method="POST", body={"face_mask": wanted})
        assert status == 200 and json.loads(body)["face_mask"] == wanted
        assert fake.FakeHistoryCamera.face_mask is shown and told() is shown
    # a refused change leaves it alone, and so does reading
    assert call(companion, f"/cam/{CAM}/api/v1/privacy", method="POST", body={"face_mask": "no"})[0] == 400
    assert call(companion, f"/cam/{CAM}/api/v1/privacy")[0] == 200
    assert told() is True


def test_forget_removes_history(companion):
    companion.history.add_records(CAM, [json.dumps({"t": iso(time.time()), "motion": 0.1})])
    assert call(companion, f"/api/cameras/{CAM}", method="DELETE")[0] == 200
    assert companion.history.counts(CAM)["records"] == 0


def test_ui_has_timeline(companion):
    status, body, _ = call(companion, "/", client=False)
    assert b'id="timeline"' in body and b"/static/timeline.js" in body
    status, body, _ = call(companion, "/static/timeline.js", client=False)
    assert status == 200 and b"const Timeline" in body


# ---- live view gives way ----------------------------------------------------

def test_live_frame_paused_by_camera_is_passed_through(companion):
    """The camera says its live view gave way to a slow request: the proxy
    passes the 503, the marker header and the reason on to the UI."""
    fake.FakeHistoryCamera.busy = ["clip"]
    status, body, headers = call(companion, f"/cam/{CAM}/api/v1/frame.jpg")
    assert status == 503
    assert headers["X-Cambot-Live"] == "paused"
    assert headers["Retry-After"] == "1"
    data = json.loads(body)
    assert data["live"] == "paused" and data["reason"] == "request" and data["request"] == "clip"
    fake.FakeHistoryCamera.busy = []
    status, body, headers = call(companion, f"/cam/{CAM}/api/v1/frame.jpg")
    assert status == 200 and body == fake.TINY_JPEG and "X-Cambot-Live" not in headers


def test_live_view_gives_way_to_a_clip(companion):
    """While the companion streams a clip from the camera, live frames answer
    "paused" (from the companion itself, so older firmware does not stall),
    and resume when the clip ends."""
    now = time.time() // 60 * 60
    fake.FakeHistoryCamera.history.record_minutes(now - 120, now)
    fake.FakeHistoryCamera.clip_delay = 0.05
    url = clip(companion, now - 120, now - 60)
    done = {}
    worker = threading.Thread(target=lambda: done.update(result=call(companion, url, client=False)))
    worker.start()
    try:
        deadline = time.time() + 5
        while not gets("/api/v1/clip.mjpg") and time.time() < deadline:
            time.sleep(0.01)
        fake.FakeHistoryCamera.seen = []
        status, body, headers = call(companion, f"/cam/{CAM}/api/v1/frame.jpg")
        assert status == 503 and headers["X-Cambot-Live"] == "paused"
        assert json.loads(body)["request"] == "clip"
        assert not gets("/api/v1/frame.jpg")  # the camera was not asked
    finally:
        worker.join(10)
    assert done["result"][0] == 200
    status, body, _ = call(companion, f"/cam/{CAM}/api/v1/frame.jpg")
    assert status == 200 and body == fake.TINY_JPEG


def test_fake_camera_pauses_live_view_during_recorded_frame(cam_srv):
    """The fake camera mirrors the firmware: a live frame asked for while a
    recorded frame is being read gets the paused reply."""
    now = time.time()
    fake.FakeHistoryCamera.history.record_minutes(now - 120, now)
    fake.FakeHistoryCamera.frame_delay = 0.5
    host = f"127.0.0.1:{cam_srv.server_address[1]}"
    worker = threading.Thread(target=lambda: camera.request(host, f"/api/v1/frame/{iso(now - 60)}", token=fake.TOKEN))
    worker.start()
    try:
        deadline = time.time() + 5
        while not fake.FakeHistoryCamera.busy and time.time() < deadline:
            time.sleep(0.01)
        resp = camera.request(host, "/api/v1/frame.jpg", token=fake.TOKEN)
        assert resp.status == 503 and resp.headers["X-Cambot-Live"] == "paused"
        assert json.loads(resp.body)["request"] == "frame"
    finally:
        worker.join(10)
    assert camera.request(host, "/api/v1/frame.jpg", token=fake.TOKEN).status == 200
