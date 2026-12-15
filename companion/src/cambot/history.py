"""Index history (requirement A-12): a local SQLite copy of what each camera
recorded and indexed, so the Timeline and Ask reach further back than the
camera's RAM.

One file, `history.sqlite`, in the companion's settings folder. Tables:

  records  one index record (keyframe) per row, as the camera wrote it, plus
           the fields the timeline queries (time, motion, caption, nouls).
           Same key as the registrar's `fixr/registrar/index_store.py`
           (camera_id, t), so a record copied twice is kept once.
  minutes  minutes with recorded frames, from GET /api/v1/recordings. The
           camera keeps only the last 12 hours since boot in RAM; this keeps
           them after that. `motion` is the minute's peak motion, 0..1; NULL
           is "not known", which is not "no movement". Firmware before
           motion_max does not send it; the sync reads it from the card later
           (`hours_without_motion`), and sets `motion_checked` on a minute the
           card no longer has.
  sync     per camera: the read_index_page cursor (so a restart resumes where
           it stopped), the last recordings sync, and the camera state the
           Timeline explains (clock synced, indexing on, face masking on,
           whether its firmware can report motion, last error).

Times are stored as Unix seconds (REAL for records, INTEGER minute starts).
"""

from __future__ import annotations

import json
import sqlite3
import threading
import time
from datetime import datetime, timezone
from pathlib import Path

SCHEMA_VERSION = 2
# Records stamped before this are from a camera whose clock was not set.
EARLIEST = datetime(2020, 1, 1, tzinfo=timezone.utc).timestamp()
MAX_LINE = 64 * 1024

_SCHEMA = """
CREATE TABLE IF NOT EXISTS records (
    camera_id TEXT NOT NULL,
    t TEXT NOT NULL,
    ts REAL NOT NULL,
    motion REAL,
    caption TEXT NOT NULL DEFAULT '',
    watch TEXT NOT NULL DEFAULT '{}',
    line TEXT NOT NULL,
    PRIMARY KEY (camera_id, t)
);
CREATE INDEX IF NOT EXISTS records_ts ON records (camera_id, ts);
CREATE TABLE IF NOT EXISTS minutes (
    camera_id TEXT NOT NULL,
    minute INTEGER NOT NULL,
    frames INTEGER NOT NULL,
    motion REAL,
    motion_checked INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (camera_id, minute)
);
CREATE TABLE IF NOT EXISTS sync (
    camera_id TEXT PRIMARY KEY,
    cursor TEXT NOT NULL DEFAULT '',
    backfill_done INTEGER NOT NULL DEFAULT 0,
    recordings_at REAL,
    index_at REAL,
    last_try REAL,
    last_ok REAL,
    last_error TEXT NOT NULL DEFAULT '',
    online INTEGER,
    time_synced INTEGER,
    indexing INTEGER,
    watch INTEGER,
    recording INTEGER,
    hours_kept INTEGER,
    index_api TEXT NOT NULL DEFAULT '',
    face_mask INTEGER,
    motion_api INTEGER
);
"""

# Columns added since version 1, for a history.sqlite that already exists.
_ADDED = (
    ("minutes", "motion", "REAL"),
    ("minutes", "motion_checked", "INTEGER NOT NULL DEFAULT 0"),
    ("sync", "face_mask", "INTEGER"),
    ("sync", "motion_api", "INTEGER"),
)

_SYNC_FIELDS = ("cursor", "backfill_done", "recordings_at", "index_at", "last_try", "last_ok", "last_error",
                "online", "time_synced", "indexing", "watch", "recording", "hours_kept", "index_api",
                "face_mask", "motion_api")


def parse_time(value) -> float | None:
    """ISO 8601 (with Z or an offset; naive means UTC) to Unix seconds."""
    if not isinstance(value, str) or not value.strip():
        return None
    text = value.strip()
    if text.endswith("Z"):
        text = text[:-1] + "+00:00"
    try:
        parsed = datetime.fromisoformat(text)
    except ValueError:
        return None
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=timezone.utc)
    return parsed.timestamp()


def iso(ts: float) -> str:
    """Unix seconds to the camera's time format, e.g. 2026-12-14T10:04:05Z."""
    return datetime.fromtimestamp(int(ts), timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def motion_level(value) -> float | None:
    """A motion level 0..1, or None for anything else."""
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not 0 <= value <= 1:
        return None
    return float(value)


def noul_scores(watch) -> dict[str, float]:
    """The record's `watch` map as {question: score 0..1}. Accepts a number or
    an object with a numeric `score` per question; drops anything else."""
    out: dict[str, float] = {}
    if not isinstance(watch, dict):
        return out
    for label, value in watch.items():
        if isinstance(value, dict):
            value = value.get("score")
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            continue
        out[str(label)[:200]] = max(0.0, min(1.0, float(value)))
    return out


def parse_record(line) -> dict | None:
    """One index line (str, bytes or a dict) to the columns kept, or None."""
    if isinstance(line, (bytes, bytearray)):
        line = bytes(line).decode("utf-8", "replace")
    if isinstance(line, str):
        if len(line) > MAX_LINE:
            return None
        try:
            row = json.loads(line)
        except ValueError:
            return None
    else:
        row = line
    if not isinstance(row, dict):
        return None
    stamp = row.get("t")
    ts = parse_time(stamp)
    if ts is None or ts < EARLIEST:
        return None
    motion = row.get("motion")
    if isinstance(motion, bool) or not isinstance(motion, (int, float)):
        motion = None
    caption = row.get("caption") if isinstance(row.get("caption"), str) else ""
    return {
        "t": stamp,
        "ts": ts,
        "motion": float(motion) if motion is not None else None,
        "caption": caption[:2000],
        "watch": json.dumps(noul_scores(row.get("watch")), separators=(",", ":")),
        "line": json.dumps(row, separators=(",", ":"), sort_keys=True),
    }


class History:
    """Thread-safe access to history.sqlite. One connection, one lock."""

    def __init__(self, path: Path) -> None:
        self.path = path
        path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.Lock()
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._db.execute("PRAGMA journal_mode=WAL")
        self._db.execute("PRAGMA busy_timeout=4000")
        self._db.executescript(_SCHEMA)
        for table, column, kind in _ADDED:
            if column not in {row[1] for row in self._db.execute(f"PRAGMA table_info({table})")}:
                self._db.execute(f"ALTER TABLE {table} ADD COLUMN {column} {kind}")
        self._db.execute(f"PRAGMA user_version={SCHEMA_VERSION}")
        self._db.commit()

    def close(self) -> None:
        with self._lock:
            self._db.close()

    # ---- writes -------------------------------------------------------
    def add_records(self, camera_id: str, lines) -> int:
        """Insert index lines; returns how many were new."""
        rows = [r for r in (parse_record(line) for line in lines) if r]
        if not rows:
            return 0
        added = 0
        with self._lock:
            for r in rows:
                cur = self._db.execute(
                    "INSERT OR IGNORE INTO records(camera_id, t, ts, motion, caption, watch, line)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?)",
                    (camera_id, r["t"], r["ts"], r["motion"], r["caption"], r["watch"], r["line"]),
                )
                added += cur.rowcount
            self._db.commit()
        return added

    def add_minutes(self, camera_id: str, rows) -> int:
        """Insert or grow {"minute": ISO, "frames": n, "motion_max": 0..1} rows;
        returns rows kept. A row without motion_max leaves a known motion alone."""
        kept = []
        for row in rows or []:
            if not isinstance(row, dict):
                continue
            ts = parse_time(row.get("minute"))
            frames = row.get("frames")
            if ts is None or ts < EARLIEST or isinstance(frames, bool) or not isinstance(frames, int) or frames <= 0:
                continue
            kept.append((camera_id, int(ts) - int(ts) % 60, frames, motion_level(row.get("motion_max"))))
        if not kept:
            return 0
        with self._lock:
            self._db.executemany(
                "INSERT INTO minutes(camera_id, minute, frames, motion) VALUES (?, ?, ?, ?)"
                " ON CONFLICT(camera_id, minute) DO UPDATE SET frames = max(frames, excluded.frames),"
                " motion = max(coalesce(motion, excluded.motion), coalesce(excluded.motion, motion))",
                kept,
            )
            self._db.commit()
        return len(kept)

    def mark_motion_checked(self, camera_id: str, hour: int, before: float) -> None:
        """The card was read for this hour's minutes that start before
        `before`: what is still unknown stays so."""
        with self._lock:
            self._db.execute(
                "UPDATE minutes SET motion_checked = 1"
                " WHERE camera_id = ? AND minute >= ? AND minute < ? AND motion IS NULL",
                (camera_id, hour, min(hour + 3600, before)))
            self._db.commit()

    def update_sync(self, camera_id: str, **values) -> None:
        bad = set(values) - set(_SYNC_FIELDS)
        if bad:
            raise ValueError(f"unknown sync fields: {sorted(bad)}")
        if not values:
            return
        cols = ", ".join(values)
        marks = ", ".join("?" for _ in values)
        sets = ", ".join(f"{k} = excluded.{k}" for k in values)
        with self._lock:
            self._db.execute(
                f"INSERT INTO sync(camera_id, {cols}) VALUES (?, {marks})"
                f" ON CONFLICT(camera_id) DO UPDATE SET {sets}",
                (camera_id, *values.values()),
            )
            self._db.commit()

    def forget(self, camera_id: str) -> None:
        with self._lock:
            for table in ("records", "minutes", "sync"):
                self._db.execute(f"DELETE FROM {table} WHERE camera_id = ?", (camera_id,))
            self._db.commit()

    # ---- reads --------------------------------------------------------
    def sync_state(self, camera_id: str) -> dict:
        with self._lock:
            row = self._db.execute(
                f"SELECT {', '.join(_SYNC_FIELDS)} FROM sync WHERE camera_id = ?", (camera_id,)
            ).fetchone()
        state = dict(zip(_SYNC_FIELDS, row)) if row else {k: None for k in _SYNC_FIELDS}
        state["cursor"] = state.get("cursor") or ""
        state["last_error"] = state.get("last_error") or ""
        state["index_api"] = state.get("index_api") or ""
        for key in ("backfill_done", "online", "time_synced", "indexing", "watch", "recording", "face_mask",
                    "motion_api"):
            if state.get(key) is not None:
                state[key] = bool(state[key])
        return state

    def counts(self, camera_id: str) -> dict:
        with self._lock:
            rec = self._db.execute(
                "SELECT COUNT(*), MIN(ts), MAX(ts), SUM(caption != ''), SUM(watch != '{}')"
                " FROM records WHERE camera_id = ?", (camera_id,)).fetchone()
            mins = self._db.execute(
                "SELECT COUNT(*), MIN(minute), MAX(minute) FROM minutes WHERE camera_id = ?",
                (camera_id,)).fetchone()
        firsts = [v for v in (rec[1], mins[1]) if v is not None]
        lasts = [v for v in (rec[2], mins[2] + 60 if mins[2] is not None else None) if v is not None]
        return {
            "records": rec[0] or 0,
            "captions": int(rec[3] or 0),
            "scored": int(rec[4] or 0),
            "minutes": mins[0] or 0,
            "first": min(firsts) if firsts else None,
            "last": max(lasts) if lasts else None,
        }

    def minutes(self, camera_id: str, start: float, end: float) -> list[dict]:
        with self._lock:
            rows = self._db.execute(
                "SELECT minute, frames, motion, motion_checked FROM minutes WHERE camera_id = ? AND minute >= ? AND minute < ?"
                " ORDER BY minute", (camera_id, int(start) - int(start) % 60, end)).fetchall()
        return [{"t": m, "frames": f, "motion": motion, "motion_checked": bool(checked)}
                for m, f, motion, checked in rows]

    def hours_without_motion(self, camera_id: str, before: float) -> list[int]:
        """Starts of the UTC hours with minutes, starting before `before`,
        whose motion is not known and has not been looked for on the card,
        newest first."""
        with self._lock:
            rows = self._db.execute(
                "SELECT DISTINCT minute - minute % 3600 AS hour FROM minutes"
                " WHERE camera_id = ? AND motion IS NULL AND motion_checked = 0 AND minute < ?"
                " ORDER BY hour DESC", (camera_id, before)).fetchall()
        return [row[0] for row in rows]

    def records(self, camera_id: str, start: float, end: float, limit: int = 20000) -> tuple[list[dict], bool]:
        """Records in [start, end), oldest first. Over `limit`, keeps every
        captioned or scored record it can and thins the rest evenly; the bool
        says whether anything was left out."""
        with self._lock:
            rows = self._db.execute(
                "SELECT ts, motion, caption, watch, line FROM records"
                " WHERE camera_id = ? AND ts >= ? AND ts < ? ORDER BY ts",
                (camera_id, start, end)).fetchall()
        thinned = False
        if len(rows) > limit:
            thinned = True
            rich = [r for r in rows if r[2] or r[3] != "{}"]
            plain = [r for r in rows if not (r[2] or r[3] != "{}")]
            room = max(0, limit - len(rich))
            if len(rich) >= limit:
                step = len(rich) / limit
                rows = [rich[int(i * step)] for i in range(limit)]
            else:
                step = len(plain) / room if room else 0
                keep = [plain[int(i * step)] for i in range(room)] if room else []
                rows = sorted(rich + keep, key=lambda r: r[0])
        out = []
        for ts, motion, caption, watch, line in rows:
            item = {"t": ts, "motion": motion, "caption": caption, "nouls": json.loads(watch)}
            try:
                full = json.loads(line)
            except ValueError:
                full = {}
            for key in ("objects", "actions"):
                value = full.get(key)
                if isinstance(value, list) and value:
                    item[key] = [str(v)[:80] for v in value[:12]]
            if isinstance(full.get("robot_state"), str) and full["robot_state"]:
                item["robot_state"] = full["robot_state"][:200]
            out.append(item)
        return out, thinned


def now() -> float:
    return time.time()
