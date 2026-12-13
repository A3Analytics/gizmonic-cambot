"""Find a saved camera again after the router gives it a new address.

Cameras are saved by IP address: it is fast and works without mDNS. When a
saved camera stops answering, the server asks the Relocator to look it up by
its mDNS name in a background thread, so the camera list and live view never
wait on it. If the camera answers at a new address with the same id,
cameras.json is updated and the next request goes there.
"""

from __future__ import annotations

import threading
import time
from typing import Callable

from cambot import camera, discovery
from cambot.store import CameraStore, host_is_address, normalize_host

# Do not look the same camera up more often than this, so a camera that is
# simply off does not start an mDNS query on every poll.
RETRY_SECONDS = 30.0


def find_on_network(camera_id: str, mdns: str) -> str | None:
    return discovery.find(camera_id, mdns)


class Relocator:
    def __init__(
        self,
        store: CameraStore,
        find: Callable[[str, str], str | None] | None = None,
        ping: Callable[[str], dict] | None = None,
        retry_seconds: float = RETRY_SECONDS,
    ) -> None:
        self.store = store
        self._find = find or (lambda camera_id, mdns: find_on_network(camera_id, mdns))
        self._ping = ping or (lambda host: camera.ping(host, timeout=2.0))
        self.retry_seconds = retry_seconds
        self._lock = threading.Lock()
        self._running: set[str] = set()
        self._last: dict[str, float] = {}

    def request(self, camera_id: str) -> bool:
        """Start a background lookup unless one ran recently. True if started."""
        now = time.monotonic()
        with self._lock:
            if camera_id in self._running:
                return False
            last = self._last.get(camera_id)
            if last is not None and now - last < self.retry_seconds:
                return False
            self._running.add(camera_id)
            self._last[camera_id] = now
        threading.Thread(target=self._run, args=(camera_id,), daemon=True,
                         name=f"relocate-{camera_id}").start()
        return True

    def searching(self, camera_id: str) -> bool:
        with self._lock:
            return camera_id in self._running

    def _run(self, camera_id: str) -> None:
        try:
            self.relocate(camera_id)
        finally:
            with self._lock:
                self._running.discard(camera_id)

    def relocate(self, camera_id: str) -> str | None:
        """Look the camera up now. Returns its new host if it moved, else None."""
        cam = self.store.get(camera_id)
        if cam is None or not host_is_address(cam.host):
            # A name the user typed is resolved on every request already.
            return None
        try:
            found = self._find(cam.id, cam.mdns)
        except Exception:  # discovery must never take the server down
            return None
        if not found:
            return None
        try:
            new_host = normalize_host(found)
        except ValueError:
            return None
        if new_host == cam.host:
            return None
        try:
            info = self._ping(new_host)
        except camera.CameraError:
            return None
        if str(info.get("id", "")) != cam.id:
            return None
        if not self.store.update_host(cam.id, cam.host, new_host):
            return None
        with self._lock:
            self._last.pop(cam.id, None)
        return new_host
