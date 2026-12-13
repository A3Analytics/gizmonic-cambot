"""HTTP calls from the companion to a camera."""

from __future__ import annotations

import json
import re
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


TOKEN_PREFIX = "cbt_"


def is_token(value: str) -> bool:
    """True for a camera API token; False for a password saved by older versions."""
    return value.startswith(TOKEN_PREFIX)


def token_name() -> str:
    """The name this computer's tokens get on the camera, e.g. "cambot on bench-mac"."""
    host = socket.gethostname().split(".")[0]
    host = re.sub(r'[^\x20-\x7e]|["\\]', "", host) or "this computer"
    return ("cambot on " + host)[:31]


class NoTokens(CameraError):
    """The camera's firmware predates API tokens."""


def create_token(host: str, password: str, name: str | None = None) -> str:
    """Log in with the camera password and return a new named API token.

    Raises NoTokens for firmware without /api/v1/tokens, and CameraError with
    status 401 (wrong password), 429 (too many tries) or 409 (no room) else.
    The password and token never appear in an error message.
    """
    body = json.dumps({"password": password, "name": name or token_name()}).encode()
    resp = request(host, "/api/v1/tokens", method="POST", body=body, content_type="application/json")
    try:
        data = json.loads(resp.body) if resp.body else {}
    except ValueError:
        data = {}
    if not isinstance(data, dict):
        data = {}
    if resp.status == 201 and is_token(str(data.get("token", ""))):
        return str(data["token"])
    if resp.status in (404, 405):
        raise NoTokens("This camera's firmware has no API tokens yet.", status=404)
    if resp.status == 401:
        raise CameraError("The camera did not accept that password.", status=401)
    if resp.status == 429:
        wait = data.get("retry_after")
        when = f" Wait {int(wait)} seconds and try again." if isinstance(wait, int) else " Wait a little and try again."
        raise CameraError("Too many wrong passwords." + when, status=429)
    if resp.status == 409 and data.get("error") == "full":
        raise CameraError(
            "The camera has no room for another token. Revoke one it no longer needs, then try again.", status=409
        )
    raise CameraError(f"The camera answered HTTP {resp.status} when asked for a token.")


def revoke_current_token(host: str, token: str) -> None:
    """Best effort: revoke the token used for this call (when replacing it)."""
    resp = request(host, "/api/v1/tokens", token=token, timeout=4.0)
    if resp.status != 200:
        return
    try:
        tokens = json.loads(resp.body).get("tokens", [])
    except (ValueError, AttributeError):
        return
    for item in tokens:
        if isinstance(item, dict) and item.get("current") is True and isinstance(item.get("id"), int):
            request(host, f"/api/v1/tokens/{item['id']}", token=token, method="DELETE", timeout=4.0)
            return
