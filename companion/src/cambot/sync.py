"""Background index sync (requirement A-12).

One thread per saved camera copies what the camera recorded and indexed into
history.sqlite (history.py). Each pass:

1. Reads the camera state: GET /api/v1/health (clock synced, indexing and
   watch on, recording), or /api/v1/status, /indexing and /jev on firmware
   without /api/v1/health.
2. If the camera clock is synced, copies the minutes with frames since the
   last pass from GET /api/v1/recordings (the camera keeps 12 hours in RAM),
   with each minute's peak motion.
3. Copies index records. MCP `read_index_page` walks the index files on the
   card from a saved cursor; at the end the camera parks the cursor after
   the last line, so the next pass picks up only new records. The cursor is
   saved after every page, so a restart resumes where it stopped. Firmware
   without the MCP tool falls back to GET /api/v1/index/latest each pass.
4. Once the index is caught up, for minutes saved without a motion level (an
   older firmware listed them, or the camera restarted in them), reads the
   levels from the card: GET /api/v1/recordings/motion, one hour a pass,
   newest first. Older firmware answers 404; the minutes stay "not known" and
   are asked for again, so they fill in after an update. A read that fails or
   takes too long is only retried later; it does not fail the pass.

It runs gently: a pass a minute, a few seconds between pages while it
catches up, and at most PAGES_PER_PASS pages before it lets the camera
rest. When indexing and watch questions are both off and the walk is done,
it only looks for new records every IDLE_INDEX_S. A camera that does not
answer is retried less often (up to every 5 minutes). Nothing here runs on
the live-view path, and nothing is ever written to a camera.
"""

from __future__ import annotations

import json
import math
import threading
import time

from cambot import camera
from cambot.history import History, iso, parse_time
from cambot.store import CameraStore

INTERVAL_S = 60.0          # a normal pass
CATCH_UP_S = 5.0           # next pass while the card walk is not done
PAGE_PAUSE_S = 1.0         # between read_index_page calls in one pass
PAGES_PER_PASS = 20        # up to 800 records a pass
PAGE_LIMIT = 40            # the firmware's own maximum
IDLE_INDEX_S = 600.0       # indexing off: look for new records this often
MAX_BACKOFF_S = 300.0
RECORDINGS_MAX_MIN = 720   # the camera keeps 720 minute slots
MOTION_TRIES = 3           # failed reads of one hour's motion before leaving it until a restart
MOTION_SETTLE_S = 180.0    # leave minutes newer than this: still being written or re-dated
CURSOR_RESET_AFTER = 3     # failed pages in a row before walking from the start


class SyncError(Exception):
    pass


class Unauthorized(SyncError):
    pass


def _get_json(host: str, token: str, path: str, timeout: float = 8.0):
    """GET a camera route. Returns (status, parsed JSON or None)."""
    resp = camera.request(host, path, token=token, timeout=timeout)
    if resp.status == 401:
        raise Unauthorized("The camera no longer accepts this computer's token.")
    data = None
    if resp.status == 200 and resp.body:
        try:
            data = json.loads(resp.body)
        except ValueError:
            data = None
    return resp.status, data


def camera_state(host: str, token: str) -> dict:
    """Clock, indexing, watch and recording state, from /api/v1/health or older routes."""
    status, data = _get_json(host, token, "/api/v1/health")
    if status == 200 and isinstance(data, dict):
        return {
            "time_synced": bool(data.get("time_synced")),
            "indexing": bool(data.get("indexing")),
            "watch": bool(data.get("watch")),
            "recording": bool(data.get("recording")),
            "hours_kept": data.get("hours_kept") if isinstance(data.get("hours_kept"), int) else None,
            "face_mask": data.get("face_mask") if isinstance(data.get("face_mask"), bool) else None,
        }
    state: dict = {"hours_kept": None}
    _, st = _get_json(host, token, "/api/v1/status")
    st = st if isinstance(st, dict) else {}
    state["time_synced"] = bool(st.get("time_synced"))
    state["recording"] = bool(st.get("recording"))
    privacy = st.get("privacy")
    mask = privacy.get("enabled") if isinstance(privacy, dict) else None
    state["face_mask"] = mask if isinstance(mask, bool) else None
    for key, path in (("indexing", "/api/v1/indexing"), ("watch", "/api/v1/jev")):
        _, flag = _get_json(host, token, path)
        state[key] = bool(flag.get("enabled")) if isinstance(flag, dict) else False
    return state


def mcp_tool(host: str, token: str, name: str, arguments: dict, timeout: float = 30.0) -> str:
    """Call a camera MCP tool and return its text. Raises SyncError when the
    tool is missing or fails, Unauthorized on 401, CameraError offline."""
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call",
                       "params": {"name": name, "arguments": arguments}}).encode()
    resp = camera.request(host, "/mcp", token=token, method="POST", body=body,
                          content_type="application/json", timeout=timeout)
    if resp.status == 401:
        raise Unauthorized("The camera no longer accepts this computer's token.")
    if resp.status != 200:
        raise SyncError(f"/mcp answered HTTP {resp.status}")
    try:
        message = json.loads(resp.body)
    except ValueError:
        raise SyncError("/mcp answered with something other than JSON") from None
    result = message.get("result") if isinstance(message, dict) else None
    if not isinstance(result, dict):
        raise SyncError("the camera has no such MCP tool")
    text = "\n".join(str(b.get("text", "")) for b in result.get("content") or []
                     if isinstance(b, dict) and b.get("type") == "text")
    if result.get("isError"):
        raise SyncError(text or "the tool failed")
    return text


class Syncer:
    """Starts one sync thread per saved camera and stops it when the camera is forgotten."""

    def __init__(self, store: CameraStore, history: History, interval: float = INTERVAL_S,
                 catch_up: float = CATCH_UP_S, page_pause: float = PAGE_PAUSE_S,
                 idle_index: float = IDLE_INDEX_S, max_backoff: float = MAX_BACKOFF_S) -> None:
        self.store = store
        self.history = history
        self.interval = interval
        self.catch_up = catch_up
        self.page_pause = page_pause
        self.idle_index = idle_index
        self.max_backoff = max_backoff
        self._workers: dict[str, tuple[threading.Thread, threading.Event, threading.Event]] = {}
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._fails: dict[str, int] = {}
        self._cursor_fails: dict[str, int] = {}
        self._motion_fails: dict[tuple[str, int], int] = {}
        self._busy: set[str] = set()

    # ---- lifecycle ----------------------------------------------------
    def start(self, reconcile_every: float = 5.0) -> None:
        def loop() -> None:
            while not self._stop.is_set():
                self.reconcile()
                self._stop.wait(reconcile_every)
        threading.Thread(target=loop, name="history-sync", daemon=True).start()

    def stop(self) -> None:
        self._stop.set()
        with self._lock:
            for _, stop, wake in self._workers.values():
                stop.set()
                wake.set()

    def reconcile(self) -> None:
        """Start workers for new cameras; stop the ones for forgotten cameras."""
        ids = {c.id for c in self.store.list()}
        with self._lock:
            for camera_id in list(self._workers):
                if camera_id not in ids:
                    _, stop, wake = self._workers.pop(camera_id)
                    stop.set()
                    wake.set()
            for camera_id in ids - set(self._workers):
                stop, wake = threading.Event(), threading.Event()
                thread = threading.Thread(target=self._run, args=(camera_id, stop, wake),
                                          name=f"history-sync-{camera_id}", daemon=True)
                self._workers[camera_id] = (thread, stop, wake)
                thread.start()

    def nudge(self, camera_id: str) -> bool:
        """Run a pass soon (the Timeline was opened). False if there is no worker."""
        with self._lock:
            worker = self._workers.get(camera_id)
        if worker:
            worker[2].set()
        return bool(worker)

    def busy(self, camera_id: str) -> bool:
        return camera_id in self._busy

    def _run(self, camera_id: str, stop: threading.Event, wake: threading.Event) -> None:
        while not stop.is_set() and not self._stop.is_set():
            try:
                delay = self.sync_once(camera_id, stop)
            except Exception as exc:  # never let one camera kill its thread
                self.history.update_sync(camera_id, last_error=f"sync failed: {type(exc).__name__}")
                delay = self.max_backoff
            if delay is None:
                return
            wake.wait(delay)
            wake.clear()

    # ---- one pass -----------------------------------------------------
    def sync_once(self, camera_id: str, stop: threading.Event | None = None) -> float | None:
        """One pass for one camera. Returns seconds until the next pass, or
        None when the camera is no longer saved."""
        cam = self.store.get(camera_id)
        if cam is None:
            return None
        token = self.store.token(camera_id)
        started = time.time()
        if not camera.is_token(token):
            # Saved by an older companion with its password; the server swaps
            # it for a token on first use (open the camera once).
            self.history.update_sync(camera_id, last_try=started,
                                     last_error="Waiting for this computer's token. Open the camera once.")
            return self.max_backoff
        self._busy.add(camera_id)
        try:
            return self._pass(camera_id, cam.host, token, started, stop)
        finally:
            self._busy.discard(camera_id)

    def _pass(self, camera_id: str, host: str, token: str, started: float,
              stop: threading.Event | None) -> float:
        prev = self.history.sync_state(camera_id)
        self.history.update_sync(camera_id, last_try=started)
        try:
            state = camera_state(host, token)
        except camera.CameraError:
            return self._failed(camera_id, "The camera did not answer. Showing the history saved on this computer.",
                                online=False)
        except Unauthorized as exc:
            self.history.update_sync(camera_id, online=True, last_error=str(exc))
            return self.max_backoff
        self.history.update_sync(camera_id, online=True, **{k: v for k, v in state.items()})
        try:
            if state["time_synced"]:
                self._copy_recordings(camera_id, host, token, prev.get("recordings_at"), started)
            done = self._copy_index(camera_id, host, token, prev, state, started, stop)
            done = done and self._copy_motion(camera_id, host, token, started - MOTION_SETTLE_S)
        except camera.CameraError:
            return self._failed(camera_id, "The camera stopped answering during sync.", online=False)
        except Unauthorized as exc:
            self.history.update_sync(camera_id, last_error=str(exc))
            return self.max_backoff
        self._fails.pop(camera_id, None)
        self.history.update_sync(camera_id, last_ok=time.time(), last_error="")
        return self.interval if done else self.catch_up

    def _failed(self, camera_id: str, message: str, online: bool) -> float:
        fails = self._fails.get(camera_id, 0) + 1
        self._fails[camera_id] = fails
        self.history.update_sync(camera_id, online=online, last_error=message)
        return min(self.max_backoff, self.interval * (2 ** (fails - 1)))

    def _copy_recordings(self, camera_id: str, host: str, token: str, since: float | None, started: float) -> None:
        # Relative bounds use the camera's own clock, so laptop clock skew
        # does not leave gaps. Two minutes of overlap catch the minute that
        # was still filling last time. "-0s" is now; firmware before PR 21
        # does not know the word "now" and answered with an empty list.
        if since:
            back = min(RECORDINGS_MAX_MIN, max(2, math.ceil((started - since) / 60) + 2))
        else:
            back = RECORDINGS_MAX_MIN
        status, rows = _get_json(host, token, f"/api/v1/recordings?from=-{back}m&to=-0s")
        if status == 200 and isinstance(rows, list):
            self.history.add_minutes(camera_id, rows)
            self.history.update_sync(camera_id, recordings_at=started)
            if any(isinstance(row, dict) and "motion_max" in row for row in rows):
                self.history.update_sync(camera_id, motion_api=1)

    def _copy_motion(self, camera_id: str, host: str, token: str, before: float) -> bool:
        """Fill in the motion of one hour of saved minutes, those starting
        before `before`, from the card. Returns False when there is more to
        ask for right away."""
        fails = self._motion_fails
        hours = [h for h in self.history.hours_without_motion(camera_id, before)
                 if fails.get((camera_id, h), 0) < MOTION_TRIES]
        if not hours:
            return True
        hour = hours[0]
        key = (camera_id, hour)
        path = f"/api/v1/recordings/motion?from={iso(hour)}&to={iso(hour + 59 * 60)}"
        try:
            status, data = _get_json(host, token, path, timeout=30.0)
        except camera.CameraError:
            # Slow or gone. If it is gone, the next pass finds out and says so.
            fails[key] = fails.get(key, 0) + 1
            return True
        if status == 404:
            self.history.update_sync(camera_id, motion_api=0)
            return True
        rows = data.get("minutes") if isinstance(data, dict) else None
        if status != 200 or not isinstance(rows, list):
            fails[key] = fails.get(key, 0) + 1
            return True
        self.history.add_minutes(camera_id, [row for row in rows if isinstance(row, dict)
                                             and (parse_time(row.get("minute")) or before) < before])
        self.history.update_sync(camera_id, motion_api=1)
        if data.get("errors"):
            # Part of the hour could not be read; that is not "no longer there".
            fails[key] = fails.get(key, 0) + 1
            return True
        self.history.mark_motion_checked(camera_id, hour, before)
        fails.pop(key, None)
        return len(hours) == 1

    def _copy_index(self, camera_id: str, host: str, token: str, prev: dict, state: dict,
                    started: float, stop: threading.Event | None) -> bool:
        """Copy new index records. Returns True when caught up."""
        walking = not prev.get("backfill_done")
        active = state.get("indexing") or state.get("watch")
        last = prev.get("index_at") or 0
        if not walking and not active and started - last < self.idle_index:
            return True
        if prev.get("index_api") == "latest":
            return self._copy_latest(camera_id, host, token, started)
        cursor = prev.get("cursor") or ""
        for page in range(PAGES_PER_PASS):
            if stop is not None and stop.is_set():
                return False
            if page:
                time.sleep(self.page_pause)
            try:
                text = mcp_tool(host, token, "read_index_page", {"cursor": cursor, "limit": PAGE_LIMIT})
            except SyncError as exc:
                return self._page_failed(camera_id, host, token, cursor, str(exc), started)
            try:
                data = json.loads(text) if text else {}
            except ValueError:
                data = None
            if not isinstance(data, dict):
                return self._page_failed(camera_id, host, token, cursor, "page was not JSON", started)
            self._cursor_fails.pop(camera_id, None)
            lines = [ln for ln in data.get("lines") or [] if isinstance(ln, str)]
            self.history.add_records(camera_id, lines)
            done = bool(data.get("done"))
            nxt = str(data.get("next") or "") or cursor
            self.history.update_sync(camera_id, cursor=nxt, backfill_done=int(done), index_at=started,
                                     index_api="page")
            cursor = nxt
            if done:
                return True
        return False

    def _page_failed(self, camera_id: str, host: str, token: str, cursor: str, why: str, started: float) -> bool:
        if "no such" in why or "unknown tool" in why or "HTTP 404" in why:
            # Firmware without the MCP tool: newest record each pass instead.
            self.history.update_sync(camera_id, index_api="latest", backfill_done=1)
            return self._copy_latest(camera_id, host, token, started)
        if not cursor:
            # The firmware answers "index page failed" when the card has no
            # index folder yet (nothing indexed) or cannot be read.
            self.history.update_sync(camera_id, backfill_done=1, index_at=started)
            return True
        fails = self._cursor_fails.get(camera_id, 0) + 1
        self._cursor_fails[camera_id] = fails
        if fails >= CURSOR_RESET_AFTER:
            # The cursor may point at files that are gone (card swapped or
            # formatted). Walk from the start; records already copied are kept once.
            self._cursor_fails.pop(camera_id, None)
            self.history.update_sync(camera_id, cursor="", backfill_done=0)
        return True

    def _copy_latest(self, camera_id: str, host: str, token: str, started: float) -> bool:
        resp = camera.request(host, "/api/v1/index/latest", token=token, timeout=8.0)
        if resp.status == 401:
            raise Unauthorized("The camera no longer accepts this computer's token.")
        if resp.status == 200 and resp.body:
            self.history.add_records(camera_id, [resp.body])
        self.history.update_sync(camera_id, index_at=started)
        return True
