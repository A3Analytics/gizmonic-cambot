"""HTTP calls from the companion to a camera."""

from __future__ import annotations

import json
import socket
import urllib.error
import urllib.request
from dataclasses import dataclass, field

# Headers from the camera that the UI needs, passed through by the proxy.
PASS_HEADERS = ("Content-Type", "X-Cambot-Privacy", "X-Cambot-Preview", "Content-Disposition")
MAX_RESPONSE = 4 * 1024 * 1024


class CameraError(Exception):
    """A camera call failed. The message is safe to show to the user."""

    def __init__(self, message: str, status: int = 502) -> None:
        super().__init__(message)
        self.status = status


@dataclass
class Response:
    status: int
    body: bytes
    headers: dict[str, str] = field(default_factory=dict)


def request(
    host: str,
    path: str,
    token: str = "",
    method: str = "GET",
    body: bytes | None = None,
    content_type: str = "",
    timeout: float = 8.0,
) -> Response:
    """Call http://host/path. HTTP error statuses come back as a Response.

    Network failures raise CameraError. The token is sent only as a bearer
    header and never appears in an error message.
    """
    req = urllib.request.Request(f"http://{host}{path}", data=body, method=method)
    if token:
        req.add_header("Authorization", "Bearer " + token)
    if content_type:
        req.add_header("Content-Type", content_type)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = resp.read(MAX_RESPONSE + 1)
            status, headers = resp.status, resp.headers
    except urllib.error.HTTPError as exc:
        data = exc.read(MAX_RESPONSE + 1)
        status, headers = exc.code, exc.headers
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        reason = getattr(exc, "reason", exc)
        if isinstance(reason, (TimeoutError, socket.timeout)) or "timed out" in str(reason):
            why = "it did not answer in time"
        elif isinstance(reason, ConnectionRefusedError):
            why = "the connection was refused"
        elif isinstance(reason, socket.gaierror):
            why = "that name could not be found on this network"
        else:
            why = "the network did not reach it"
        raise CameraError(
            f"Could not reach the camera at {host}: {why}. "
            "Check that it has power and that this computer is on the same network."
        ) from None
    if len(data) > MAX_RESPONSE:
        raise CameraError("The camera sent more data than expected.")
    kept = {k: headers[k] for k in PASS_HEADERS if headers.get(k)}
    return Response(status, data, kept)


def ping(host: str, timeout: float = 3.0) -> dict:
    """Unauthenticated identity check: {"ok": true, "id": "...", "fw": "..."}."""
    resp = request(host, "/api/v1/ping", timeout=timeout)
    if resp.status != 200:
        raise CameraError(f"{host} answered, but not like a Cambot (HTTP {resp.status}).")
    try:
        data = json.loads(resp.body)
    except ValueError:
        raise CameraError(f"{host} answered, but not like a Cambot.") from None
    if not isinstance(data, dict) or not data.get("id"):
        raise CameraError(f"{host} answered, but not like a Cambot.")
    return data


def check_token(host: str, token: str) -> None:
    """Raise CameraError unless the token opens /api/v1/status."""
    resp = request(host, "/api/v1/status", token=token)
    if resp.status in (401, 403):
        raise CameraError("The camera did not accept that password.", status=401)
    if resp.status != 200:
        raise CameraError(f"The camera answered HTTP {resp.status} to a status request.")
