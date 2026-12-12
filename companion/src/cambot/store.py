"""Cameras the user has added, and their API tokens.

Camera records go to cameras.json. Tokens go to a separate tokens.json that
only the user can read, so the camera list can be shown or shared without
exposing them. Requirement A-5 asks for the OS keychain first; this file is
the fallback and, for now, the only store.
"""

from __future__ import annotations

import json
import os
import re
import sys
import threading
from dataclasses import asdict, dataclass
from datetime import datetime, timezone
from ipaddress import ip_address
from pathlib import Path

_HOSTNAME = re.compile(r"^(?=.{1,253}$)[A-Za-z0-9]([A-Za-z0-9-]{0,62})(\.[A-Za-z0-9]([A-Za-z0-9-]{0,62}))*\.?$")
_CAMERA_ID = re.compile(r"^[A-Za-z0-9_-]{1,64}$")


def config_dir() -> Path:
    """Per-user folder for the companion's files. CAMBOT_HOME overrides it."""
    override = os.environ.get("CAMBOT_HOME", "").strip()
    if override:
        return Path(override)
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "cambot"
    if os.name == "nt":
        return Path(os.environ.get("APPDATA", Path.home())) / "cambot"
    return Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) / "cambot"


def normalize_host(raw: str) -> str:
    """Accept an IP address or a hostname, with an optional port.

    Returns host or host:port. Raises ValueError for anything else, including
    URLs with a scheme or a path, so a stored host cannot carry a path.
    """
    value = raw.strip()
    if not value:
        raise ValueError("Enter the camera's IP address or name.")
    if "://" in value or "/" in value or "@" in value or " " in value:
        raise ValueError("Enter only the address, for example 192.168.1.42 or cambot-ab12.local.")
    host, port = value, ""
    if value.count(":") == 1:
        host, port = value.split(":")
        if not port.isdigit() or not 0 < int(port) < 65536:
            raise ValueError("The port must be a number from 1 to 65535.")
    try:
        ip_address(host)
    except ValueError:
        if not _HOSTNAME.match(host):
            raise ValueError("That is not an IP address or a host name.") from None
    return f"{host}:{port}" if port else host


def valid_camera_id(value: str) -> bool:
    return bool(_CAMERA_ID.match(value or ""))


@dataclass
class Camera:
    id: str
    host: str
    name: str
    added: str


class CameraStore:
    def __init__(self, root: Path | None = None) -> None:
        self.root = root or config_dir()
        self._lock = threading.Lock()

    @property
    def cameras_path(self) -> Path:
        return self.root / "cameras.json"

    @property
    def tokens_path(self) -> Path:
        return self.root / "tokens.json"

    def _read(self, path: Path) -> dict:
        try:
            data = json.loads(path.read_text())
        except FileNotFoundError:
            return {}
        except (OSError, ValueError):
            return {}
        return data if isinstance(data, dict) else {}

    def _write(self, path: Path, data: dict, private: bool = False) -> None:
        self.root.mkdir(parents=True, exist_ok=True)
        tmp = path.with_suffix(".tmp")
        flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC
        fd = os.open(tmp, flags, 0o600 if private else 0o644)
        with os.fdopen(fd, "w") as f:
            json.dump(data, f, indent=2)
        if private:
            os.chmod(tmp, 0o600)
        os.replace(tmp, path)

    def list(self) -> list[Camera]:
        with self._lock:
            data = self._read(self.cameras_path)
        cams = []
        for item in data.get("cameras", []):
            try:
                cams.append(Camera(**{k: str(item[k]) for k in ("id", "host", "name", "added")}))
            except (KeyError, TypeError):
                continue
        return cams

    def get(self, camera_id: str) -> Camera | None:
        return next((c for c in self.list() if c.id == camera_id), None)

    def token(self, camera_id: str) -> str:
        with self._lock:
            return str(self._read(self.tokens_path).get(camera_id, ""))

    def save(self, camera: Camera, token: str) -> None:
        with self._lock:
            data = self._read(self.cameras_path)
            cams = [c for c in data.get("cameras", []) if c.get("id") != camera.id]
            cams.append(asdict(camera))
            self._write(self.cameras_path, {"cameras": cams})
            tokens = self._read(self.tokens_path)
            tokens[camera.id] = token
            self._write(self.tokens_path, tokens, private=True)

    def remove(self, camera_id: str) -> bool:
        with self._lock:
            data = self._read(self.cameras_path)
            cams = data.get("cameras", [])
            kept = [c for c in cams if c.get("id") != camera_id]
            if len(kept) == len(cams):
                return False
            self._write(self.cameras_path, {"cameras": kept})
            tokens = self._read(self.tokens_path)
            tokens.pop(camera_id, None)
            self._write(self.tokens_path, tokens, private=True)
            return True


def now_iso() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")
