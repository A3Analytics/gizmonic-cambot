"""A fake camera with recordings and an index, for the history sync and the
Timeline (A-9, A-12).

It answers the routes the companion reads, shaped like the firmware in
`firmware/components/recorder/` (13 Dec 2026):

- GET /api/v1/ping, /health, /api/v1/health, /status, /indexing, /jev,
  /frame.jpg, /orientation (enough for the live view). While a recorded
  frame or a clip is in progress, /frame.jpg answers 503 with
  X-Cambot-Live: paused, as the firmware's live view gives way to them
- GET /api/v1/recordings?from=&to=  minutes with frames and peak motion, last
  720 minutes only
- GET /api/v1/recordings/motion?from=&to=  the same rows from the card, at most
  60 minutes. With has_motion off, both behave like firmware before motion_max
- GET /api/v1/index/latest         204 when nothing is indexed
- GET /api/v1/frame/<ISO>          a JPEG of the nearest frame within 60 s, or 404
- GET /api/v1/clip.mjpg?from=&to=  JPEGs back to back, no multipart boundary
- POST /mcp read_index_page        one page from per-hour .jsonl "files",
  cursor "YYYY-MM-DD/HH.jsonl:<byte offset>", parked at the end when done

Run it on its own to try the UI against it:

    python test/companion/fake_history_camera.py --port 8901
"""

from __future__ import annotations

import contextlib
import io
import json
import re
import threading
import time
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlsplit

TOKEN = "cbt_" + "fedcba9876543210" * 2
CAMERA_ID = "cambot-f00d"
TINY_JPEG = b"\xff\xd8\xff\xe0fake\xff\xd9"


def iso(ts: float) -> str:
    return datetime.fromtimestamp(ts, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.000Z")


def parse_bound(text: str, now: float) -> float | None:
    """Like cambot_parse_bound: -Nm/-Nh/-Nd/-Ns, now, or ISO 8601 UTC."""
    text = text.strip()
    if text == "now":
        return now
    m = re.fullmatch(r"-(\d+)([smhd])", text)
    if m:
        return now - int(m.group(1)) * {"s": 1, "m": 60, "h": 3600, "d": 86400}[m.group(2)]
    try:
        value = datetime.fromisoformat(text.replace("Z", "+00:00"))
    except ValueError:
        return None
    if value.tzinfo is None:
        value = value.replace(tzinfo=timezone.utc)
    return value.timestamp()


def jpeg_for(ts: float, size=(320, 240)) -> bytes:
    """A real JPEG showing the time when Pillow is installed, else a tiny one."""
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        return TINY_JPEG
    shade = int(ts) % 3600 * 255 // 3600
    img = Image.new("RGB", size, (30, 40 + shade // 3, 60 + shade // 2))
    draw = ImageDraw.Draw(img)
    local = datetime.fromtimestamp(ts).strftime("%H:%M:%S")
    draw.rectangle((0, size[1] - 40, size[0], size[1]), fill=(0, 0, 0))
    draw.text((12, size[1] - 30), f"fake camera {local}", fill=(255, 255, 255))
    out = io.BytesIO()
    img.save(out, "JPEG", quality=70)
    return out.getvalue()


class History:
    """What the fake camera holds: minute counts and index lines per hour file."""

    def __init__(self) -> None:
        self.minutes: dict[int, int] = {}          # minute start -> frames, on the card
        self.motion: dict[int, float] = {}         # minute start -> peak motion, where not 0.001
        self.booted = 0.0                          # /recordings lists only minutes from here on
        self.files: dict[str, bytearray] = {}      # "YYYY-MM-DD/HH.jsonl" -> bytes
        self.lock = threading.Lock()

    def record_minutes(self, start: float, end: float, frames: int = 300, motion: float = 0.001) -> None:
        m = int(start) - int(start) % 60
        while m < end:
            self.minutes[m] = frames
            self.motion[m] = motion
            m += 60

    def add_record(self, ts: float, motion: float = 0.1, caption: str = "", watch: dict | None = None) -> dict:
        rec = {"t": iso(ts), "seg": "seg", "frame": 1, "motion": motion, "caption": caption,
               "objects": ["bench"] if caption else [], "actions": [], "robot_state": "",
               "model": "openai/gpt-4.1-mini" if caption else "typesafe/jev", "watch": watch or {},
               "verified": False}
        d = datetime.fromtimestamp(ts, timezone.utc)
        name = d.strftime("%Y-%m-%d/%H.jsonl")
        with self.lock:
            self.files.setdefault(name, bytearray()).extend(json.dumps(rec).encode() + b"\n")
        return rec

    def read_page(self, cursor: str, limit: int) -> dict | None:
        """The firmware's cambot_index_read_page, on in-memory files."""
        limit = max(1, min(40, limit))
        with self.lock:
            names = sorted(self.files)
            if not names:
                return None  # no index folder: the firmware answers "index page failed"
            path, offset = "", 0
            if cursor:
                if ".." in cursor or ":" not in cursor:
                    return None
                path, _, off = cursor.rpartition(":")
                if not off.isdigit() or not path.endswith(".jsonl"):
                    return None
                offset = int(off)
            idx = 0
            if path:
                for idx, name in enumerate(names):
                    if name == path:
                        break
                    if name > path:
                        offset = 0
                        break
                else:
                    idx = len(names)
            lines: list[str] = []
            parked = None
            while idx < len(names) and len(lines) < limit:
                data = bytes(self.files[names[idx]])
                pos = offset
                while len(lines) < limit and pos < len(data):
                    end = data.find(b"\n", pos)
                    if end < 0:
                        break
                    lines.append(data[pos:end].decode())
                    pos = end + 1
                if pos < len(data):
                    offset = pos
                    break
                parked = (names[idx], pos)
                idx += 1
                offset = 0
            done = idx >= len(names)
            if not done:
                nxt = f"{names[idx]}:{offset}"
            elif parked:
                nxt = f"{parked[0]}:{parked[1]}"
            else:
                nxt = cursor
            return {"lines": lines, "next": nxt, "done": done}

    def frames_between(self, start: float, end: float, per_minute: int = 4) -> list[float]:
        out = []
        for m in sorted(self.minutes):
            for i in range(per_minute):
                t = m + i * 60 / per_minute
                if start <= t <= end:
                    out.append(t)
        return out


class FakeHistoryCamera(BaseHTTPRequestHandler):
    history = History()
    time_synced = True
    indexing = True
    watch = False
    has_health = True
    has_mcp_pages = True
    offline = False
    seen: list[tuple[str, str]] = []
    real_jpegs = False
    clip_delay = 0.0
    card_fails = False  # the SD card cannot be read
    has_motion = True   # firmware with motion_max and /recordings/motion
    motion_hangs = False  # /recordings/motion never answers
    first_minute = 0    # the minute of the last restart: /recordings gives it no motion_max
    unreadable: set[int] = set()  # minutes whose index file cannot be read
    face_mask: bool | None = True  # None: firmware that does not say
    frame_delay = 0.0
    busy: list[str] = []      # slow requests in progress, oldest first (firmware: cambot_busy)
    busy_lock = threading.Lock()

    def log_message(self, *args):
        pass

    def _send(self, status, body=b"", ctype="application/json"):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _json(self, data, status=200):
        self._send(status, json.dumps(data).encode())

    def _authed(self):
        return self.headers.get("Authorization") == "Bearer " + TOKEN

    @staticmethod
    @contextlib.contextmanager
    def _slow(label):
        """Mark a slow request in progress, like the firmware's httpwork task."""
        cls = FakeHistoryCamera
        with cls.busy_lock:
            cls.busy.append(label)
        try:
            yield
        finally:
            with cls.busy_lock:
                cls.busy.remove(label)

    def handle_one_request(self):
        if FakeHistoryCamera.offline:
            self.rfile.readline()
            self.close_connection = True
            return  # drop the connection: looks like a camera that is not there
        super().handle_one_request()

    def do_GET(self):
        cls = FakeHistoryCamera
        cls.seen.append(("GET", self.path))
        parts = urlsplit(self.path)
        path, query = parts.path, parse_qs(parts.query)
        now = time.time()
        if path == "/api/v1/ping":
            return self._json({"ok": True, "id": CAMERA_ID, "fw": "fake"})
        if path == "/health":
            return self._json({"status": "ok", "id": CAMERA_ID, "configured": True})
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if path == "/api/v1/health":
            if not cls.has_health:
                return self._send(404, b"Nothing matches the given URI", "text/html")
            return self._json({"status": "ok", "problems": [] if cls.time_synced else ["time_not_synced"],
                               "id": CAMERA_ID, "time_synced": cls.time_synced, "recording": cls.time_synced,
                               "indexing": cls.indexing, "watch": cls.watch, "hours_kept": 3,
                               **({} if cls.face_mask is None else {"face_mask": cls.face_mask})})
        if path == "/api/v1/status":
            return self._json({"camera": "ok", "time_synced": cls.time_synced, "recording": True, "sd": "ok",
                               "privacy": None if cls.face_mask is None else {"enabled": cls.face_mask}})
        if path == "/api/v1/indexing":
            return self._json({"enabled": cls.indexing})
        if path == "/api/v1/jev":
            return self._json({"enabled": cls.watch})
        if path == "/api/v1/recordings":
            start = parse_bound(query.get("from", [""])[0], now)
            end = parse_bound(query.get("to", [""])[0], now)
            if start is None or end is None or end < start:
                return self._send(200, b"[]")
            start = max(start, end - 720 * 60)
            rows = self._minute_rows(max(start, cls.history.booted), end)
            for row in rows:
                if parse_bound(row["minute"], now) == cls.first_minute:
                    row.pop("motion_max", None)
            return self._json(rows)
        if path == "/api/v1/recordings/motion" and cls.has_motion:
            if cls.motion_hangs:
                time.sleep(0.5)
                self.close_connection = True
                return None
            start = parse_bound(query.get("from", [""])[0], now)
            end = parse_bound(query.get("to", [""])[0], now)
            if start is None or end is None or end < start or end // 60 - start // 60 >= 60:
                return self._send(400, b"bad range: at most 60 minutes", "text/html")
            rows = self._minute_rows(start, end)
            good = [r for r in rows if parse_bound(r["minute"], now) not in cls.unreadable]
            if cls.card_fails or (rows and not good):
                return self._send(503, b"could not read the SD card\n", "text/plain")
            with self._slow("motion"):
                return self._json({"errors": len(rows) - len(good), "minutes": good})
        if path == "/api/v1/frame.jpg":
            with cls.busy_lock:
                busy = list(cls.busy)
            if busy:
                body = json.dumps({"error": "Live view paused while the camera answers another request.",
                                   "live": "paused", "reason": "request", "request": busy[0],
                                   "waiting": len(busy)}).encode()
                self.send_response(503)
                self.send_header("Content-Type", "application/json")
                self.send_header("X-Cambot-Live", "paused")
                self.send_header("Retry-After", "1")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                return self.wfile.write(body)
            body = jpeg_for(now) if cls.real_jpegs else TINY_JPEG
            self.send_response(200)
            self.send_header("Content-Type", "image/jpeg")
            self.send_header("X-Cambot-Privacy", "off" if cls.face_mask is False else "clear")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            return self.wfile.write(body)
        if path == "/api/v1/orientation":
            return self._json({"orientation": "rotate180"})
        if path == "/api/v1/privacy" and cls.face_mask is not None:
            return self._json({"face_mask": "on" if cls.face_mask else "off"})
        if path == "/api/v1/index/latest":
            with cls.history.lock:
                files = sorted(cls.history.files)
                last = bytes(cls.history.files[files[-1]]).strip().rsplit(b"\n", 1)[-1] if files else b""
            if not last:
                return self._send(204, b"", "text/html")
            return self._send(200, last)
        if path.startswith("/api/v1/frame/"):
            with self._slow("frame"):
                return self._frame_at(path, now)
        if path == "/api/v1/clip.mjpg":
            with self._slow("clip"):
                return self._clip(query, now)
        return self._send(404, b"Nothing matches the given URI", "text/html")

    def _minute_rows(self, start, end):
        cls = FakeHistoryCamera
        rows = [{"minute": iso(m), "frames": f} for m, f in sorted(cls.history.minutes.items())
                if start - start % 60 <= m <= end]
        if cls.has_motion:
            for row in rows:
                row["motion_max"] = cls.history.motion.get(int(parse_bound(row["minute"], 0)), 0.001)
        return rows

    def _frame_at(self, path, now):
        cls = FakeHistoryCamera
        if cls.frame_delay:
            time.sleep(cls.frame_delay)
        when = parse_bound(unquote(path[len("/api/v1/frame/"):]).removesuffix(".jpg"), now)
        if when is None:
            return self._send(400, b"bad time", "text/html")
        frames = cls.history.frames_between(when - 60, when + 60)
        if not frames:
            return self._send(404, b"Nothing matches the given URI", "text/html")
        if cls.card_fails:
            return self._send(503, b"could not read the SD card\n", "text/plain")
        best = min(frames, key=lambda t: abs(t - when))
        body = jpeg_for(best) if cls.real_jpegs else TINY_JPEG
        self.send_response(200)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("X-Cambot-Privacy", "off" if cls.face_mask is False else "clear")
        self.send_header("X-Cambot-Time", iso(best))
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        return self.wfile.write(body)

    def _clip(self, query, now):
        cls = FakeHistoryCamera
        start = parse_bound(query.get("from", [""])[0], now)
        end = parse_bound(query.get("to", [""])[0], now)
        if start is None or end is None:
            return self._send(400, b"bad range", "text/html")
        if cls.card_fails:
            return self._send(503, b"could not read the SD card\n", "text/plain")
        if not cls.history.frames_between(start, end):
            return self._send(404, b"no pictures in that range\n", "text/plain")
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        for t in cls.history.frames_between(start, end):
            body = jpeg_for(t) if cls.real_jpegs else TINY_JPEG
            self.wfile.write(f"{len(body):x}\r\n".encode() + body + b"\r\n")
            if cls.clip_delay:
                time.sleep(cls.clip_delay)
        self.wfile.write(b"0\r\n\r\n")

    def do_POST(self):
        cls = FakeHistoryCamera
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        cls.seen.append(("POST", self.path))
        if not self._authed():
            return self._send(401, b"unauthorized\n", "text/plain")
        if self.path == "/api/v1/privacy" and cls.face_mask is not None:
            wanted = json.loads(body).get("face_mask")
            if wanted not in ("on", "off"):
                return self._send(400, b"send face_mask (on or off)", "text/html")
            cls.face_mask = wanted == "on"
            return self._json({"face_mask": wanted})
        if self.path != "/mcp":
            return self._send(404, b"Nothing matches the given URI", "text/html")
        msg = json.loads(body)
        params = msg.get("params") or {}
        name = params.get("name")
        args = params.get("arguments") or {}

        def result(text, error=False):
            return self._json({"jsonrpc": "2.0", "id": msg.get("id"),
                               "result": {"content": [{"type": "text", "text": text}], "isError": error}})

        cls.seen.append(("MCP", f"{name} {args.get('cursor', '')}"))
        if name == "read_index_page" and cls.has_mcp_pages:
            page = cls.history.read_page(str(args.get("cursor") or ""), int(args.get("limit") or 40))
            if page is None:
                return result("index page failed", True)
            return result(json.dumps(page))
        return result("unknown tool", True)


def reset(time_synced=True, indexing=True, watch=False) -> History:
    cls = FakeHistoryCamera
    cls.history = History()
    cls.time_synced, cls.indexing, cls.watch = time_synced, indexing, watch
    cls.has_health = True
    cls.has_mcp_pages = True
    cls.offline = False
    cls.seen = []
    cls.real_jpegs = False
    cls.clip_delay = 0.0
    cls.frame_delay = 0.0
    cls.card_fails = False
    cls.has_motion = True
    cls.motion_hangs = False
    cls.first_minute = 0
    cls.unreadable = set()
    cls.face_mask = True
    cls.busy = []
    return cls.history


def start(port: int = 0) -> ThreadingHTTPServer:
    srv = ThreadingHTTPServer(("127.0.0.1", port), FakeHistoryCamera)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def demo_day(history: History, now: float | None = None) -> None:
    """A morning of bench work ending now: recordings, motion, captions, nouls."""
    now = now or time.time()
    start = now - 5 * 3600
    history.record_minutes(start, start + 70 * 60)
    history.record_minutes(start + 90 * 60, now - 60)
    # Levels as measured on a bench: noise 0.001 to 0.002, a moving pipette
    # 0.003 to 0.006, a person far more.
    for m in history.minutes:
        busy = (m // 900) % 3 == 1
        history.motion[m] = 0.25 if m % 5400 == 0 else 0.003 + m // 60 % 4 / 1000 if busy else 0.001 + m // 60 % 2 / 1000
    captions = ["A liquid handler on a bench, deck door closed.",
                "A person in a lab coat loads a plate onto the deck.",
                "The pipette head moves across the deck.",
                "The bench is empty; the deck door is open."]
    t = start + 30
    i = 0
    while t < now - 60:
        busy = (int(t) // 900) % 3 == 1
        caption = captions[i % len(captions)] if i % 4 == 0 else ""
        watch = {"Is a person at the bench?": 0.9 if busy else 0.1,
                 "Is the deck door open?": 0.7 if i % 9 == 0 else 0.2} if i % 2 == 0 else {}
        history.add_record(t, motion=0.25 if busy else 0.02 + (i % 5) / 100, caption=caption, watch=watch)
        t += 20 if busy else 60
        i += 1
        if start + 70 * 60 < t < start + 90 * 60:
            t = start + 90 * 60


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--port", type=int, default=8901)
    parser.add_argument("--indexing-off", action="store_true")
    parser.add_argument("--old-firmware", action="store_true", help="no motion levels, as before motion_max")
    parser.add_argument("--update-after", type=float, default=0.0,
                        help="with --old-firmware: seconds until it restarts with the new firmware")
    parser.add_argument("--mask-off", action="store_true", help="face masking off")
    parser.add_argument("--no-clock", action="store_true")
    parser.add_argument("--empty", action="store_true")
    parser.add_argument("--clip-delay", type=float, default=0.0,
                        help="seconds per clip frame, to watch the live view give way")
    args = parser.parse_args()
    hist = reset(time_synced=not args.no_clock, indexing=not args.indexing_off)
    FakeHistoryCamera.clip_delay = args.clip_delay
    FakeHistoryCamera.has_motion = not args.old_firmware
    FakeHistoryCamera.face_mask = not args.mask_off
    if not args.empty:
        demo_day(hist)
        if args.indexing_off:
            hist.files.clear()
    if args.old_firmware and args.update_after:
        def update() -> None:
            hist.booted = time.time()
            FakeHistoryCamera.has_motion = True
        threading.Timer(args.update_after, update).start()
    FakeHistoryCamera.real_jpegs = True
    FakeHistoryCamera.clip_delay = 0.05
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), FakeHistoryCamera)
    print(f"fake camera {CAMERA_ID} on 127.0.0.1:{args.port}")
    srv.serve_forever()
