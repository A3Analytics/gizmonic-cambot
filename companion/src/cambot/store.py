"""Cameras the user has added, and their API tokens.

The companion saves a named token per camera, never the camera password.
A password saved by an older companion is swapped for a token on first use.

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

    Returns host or host:port; IPv6 addresses come back in brackets
    ([2001:db8::1] or [2001:db8::1]:8080). Raises ValueError for anything
    else, including URLs with a scheme or a path, so a stored host cannot
    carry a path, and IPv6 link-local addresses, which need an interface.
    """
    value = raw.strip()
    if not value:
        raise ValueError("Enter the camera's IP address or name.")
    if "://" in value or "/" in value or "@" in value or " " in value or "%" in value:
        raise ValueError("Enter only the address, for example 192.168.1.42 or cambot-ab12.local.")
    host, port = value, ""
    if value.startswith("["):
        host, _, rest = value[1:].partition("]")
        if rest:
            if not rest.startswith(":"):
                raise ValueError("That is not an IP address or a host name.")
            port = rest[1:]
    elif value.count(":") == 1:
        host, port = value.split(":")
    if port and (not port.isdigit() or not 0 < int(port) < 65536):
        raise ValueError("The port must be a number from 1 to 65535.")
    try:
        addr = ip_address(host)
    except ValueError:
        if value.startswith("[") or not _HOSTNAME.match(host):
            raise ValueError("That is not an IP address or a host name.") from None
        addr = None
    if addr is not None and addr.version == 6:
        if addr.is_link_local:
            raise ValueError("Use the camera's IPv4 address or its name; IPv6 link-local addresses do not work here.")
        host = f"[{addr}]"
    elif value.startswith("["):
        raise ValueError("That is not an IP address or a host name.")
    return f"{host}:{port}" if port else host


def host_is_address(host: str) -> bool:
    """True when a stored host is an IP address (with or without a port)."""
    name = host[1:].partition("]")[0] if host.startswith("[") else host.rsplit(":", 1)[0]
    try:
        ip_address(name)
    except ValueError:
        return False
    return True


def mdns_name(camera_id: str) -> str:
    """The camera's mDNS host name. Firmware uses its id as the host name."""
    return f"{camera_id}.local"


def valid_camera_id(value: str) -> bool:
    return bool(_CAMERA_ID.match(value or ""))


@dataclass
class Camera:
    id: str
    host: str
    name: str
    added: str
    mdns: str = ""  # e.g. cambot-ab12.local, used to find it at a new address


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
                fields = {k: str(item[k]) for k in ("id", "host", "name", "added")}
                fields["mdns"] = str(item.get("mdns") or mdns_name(fields["id"]))
                cams.append(Camera(**fields))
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

    def set_token(self, camera_id: str, token: str, old: str) -> bool:
        """Replace a camera's saved token if it is still old (a password
        saved by an older companion, swapped for a token)."""
        with self._lock:
            tokens = self._read(self.tokens_path)
            if tokens.get(camera_id) != old:
                return False
            tokens[camera_id] = token
            self._write(self.tokens_path, tokens, private=True)
            return True

    def update_host(self, camera_id: str, old_host: str, new_host: str) -> bool:
        """Point a camera at a new address if it is still at old_host.

        Returns False when the camera is gone or its host was changed since
        (for example the user added it again). Tokens are not touched.
        """
        with self._lock:
            data = self._read(self.cameras_path)
            cams = data.get("cameras", [])
            for item in cams:
                if isinstance(item, dict) and item.get("id") == camera_id:
                    if item.get("host") != old_host:
                        return False
                    item["host"] = new_host
                    self._write(self.cameras_path, {"cameras": cams})
                    return True
            return False

    def rename(self, camera_id: str, name: str) -> bool:
        """Change the name shown for a camera. False if it is not saved."""
        with self._lock:
            data = self._read(self.cameras_path)
            cams = data.get("cameras", [])
            for item in cams:
                if isinstance(item, dict) and item.get("id") == camera_id:
                    item["name"] = name
                    self._write(self.cameras_path, {"cameras": cams})
                    return True
            return False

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
