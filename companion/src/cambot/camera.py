"""HTTP calls from the companion to a camera."""

from __future__ import annotations

import json
import re
import socket
import urllib.error
import urllib.request
from dataclasses import dataclass, field

# Headers from the camera that the UI needs, passed through by the proxy.
PASS_HEADERS = ("Content-Type", "X-Cambot-Privacy", "X-Cambot-Preview", "X-Cambot-Live", "Content-Disposition",
                "Retry-After", "X-Cambot-Time")
MAX_RESPONSE = 4 * 1024 * 1024


class CameraError(Exception):
    """A camera call failed. The message is safe to show to the user."""

    def __init__(self, message: str, status: int = 502, code: str = "") -> None:
        super().__init__(message)
        self.status = status
        self.code = code  # a short machine-readable reason for the UI, or ""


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


TOKEN_PREFIX = "cbt_"


def is_token(value: str) -> bool:
    """True for a camera API token; False for a password saved by older versions."""
    return value.startswith(TOKEN_PREFIX)


def token_name() -> str:
    """The name this computer's tokens get on the camera, e.g. "cambot on bench-mac"."""
    host = socket.gethostname().split(".")[0]
    host = re.sub(r'[^\x20-\x7e]|["\\]', "", host) or "this computer"
    return ("cambot on " + host)[:31]


def create_token(host: str, password: str, name: str | None = None) -> str:
    """Log in with the camera password and return a new named API token.

    Raises CameraError with status 401 (wrong password), 429 (too many tries),
    409 (no room) or 502 (firmware without tokens, or another answer).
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
        raise CameraError("This camera's firmware is too old for this app. Update the firmware, then add it again.")
    if resp.status == 401:
        raise CameraError("The camera did not accept that password.", status=401)
    if resp.status == 429:
        wait = data.get("retry_after")
        when = f" Wait {int(wait)} seconds and try again." if isinstance(wait, int) else " Wait a little and try again."
        raise CameraError("Too many wrong passwords." + when, status=429)
    if resp.status == 409 and data.get("error") == "not_configured":
        raise CameraError(
            "This camera is new and has no password yet. Set it up first.", status=409, code="not_configured"
        )
    if resp.status == 409 and data.get("error") == "full":
        raise CameraError(
            "The camera has no room for another token. Revoke one it no longer needs, then try again.", status=409
        )
    raise CameraError(f"The camera answered HTTP {resp.status} when asked for a token.")


_TOKEN_NAME = re.compile(r'^[\x20-\x21\x23-\x5b\x5d-\x7e]{1,31}$')


def token_name_ok(name: str) -> bool:
    """The firmware's rule for a token name (auth.c, cambot_auth_check_name)."""
    return bool(_TOKEN_NAME.match(name))


def mdns_answers(mdns: str, camera_id: str) -> bool:
    """True if this computer reaches this camera by its mDNS name."""
    try:
        return ping(mdns, timeout=2.0).get("id") == camera_id
    except CameraError:
        return False


def list_tokens(host: str, token: str) -> list[dict]:
    """The tokens on the camera: [{"id", "name", "created", "current"}]. The
    camera never shows their values; `created` is Unix seconds or None."""
    resp = request(host, "/api/v1/tokens", token=token)
    if resp.status == 401:
        raise CameraError("The camera did not accept this computer's token.", status=401)
    try:
        items = json.loads(resp.body)["tokens"] if resp.status == 200 else None
        return [{"id": int(i["id"]), "name": str(i["name"]), "current": i["current"] is True,
                 "created": i["created"] if isinstance(i["created"], int) else None} for i in items]
    except (ValueError, KeyError, TypeError):
        raise CameraError(f"The camera answered HTTP {resp.status} when asked for its connected apps.") from None


def revoke_token(host: str, token: str, token_id: int) -> None:
    """Revoke another client's token. One that is already gone is fine."""
    resp = request(host, f"/api/v1/tokens/{token_id}", token=token, method="DELETE")
    if resp.status == 401:
        raise CameraError("The camera did not accept this computer's token.", status=401)
    if resp.status not in (204, 404):
        raise CameraError("The camera could not remove that connection. Try again.")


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


def health(host: str, timeout: float = 3.0) -> dict:
    """Unauthenticated `/health`. Raises CameraError if it is not JSON."""
    resp = request(host, "/health", timeout=timeout)
    try:
        data = json.loads(resp.body) if resp.status == 200 else None
    except ValueError:
        data = None
    if not isinstance(data, dict):
        raise CameraError(f"{host} did not report its health (HTTP {resp.status}).")
    return data


def is_configured(host: str, timeout: float = 3.0) -> bool | None:
    """True if the camera has an admin password, False if it is new, None if unknown."""
    try:
        value = health(host, timeout).get("configured")
    except CameraError:
        return None
    return value if isinstance(value, bool) else None


# ---- first-run setup (requirement A-5, API P-3) ---------------------------

# The code alphabet the firmware uses: no 0/O or 1/I (setup_page.c).
_SETUP_CODE = re.compile(r"^[A-HJ-NP-Z2-9]{12}$")
_PASSWORD = re.compile(r"^[!-~]{10,64}$")


def parse_setup_code(raw: str) -> str:
    """Return the 12-character setup code from a code or a pasted setup link.

    Accepts `http://<ip>/setup#code=XXXXXXXXXXXX`, `code=...`, or the code
    alone, in any case, with spaces or dashes. Raises ValueError (with a
    message that never repeats the input) when it is not a code.
    """
    value = raw.strip()
    m = re.search(r"code=([^&\s]*)", value)
    if m:
        value = m.group(1)
    value = re.sub(r"[\s-]", "", value).upper()
    if not _SETUP_CODE.match(value):
        raise ValueError(
            "That is not a setup code. It has 12 letters and digits; paste the whole setup link if you have it."
        )
    return value


def password_problem(password: str) -> str:
    """Why the firmware would refuse this admin password, or "" if it is fine."""
    if " " in password:
        return "The password cannot contain spaces."
    if not 10 <= len(password) <= 64:
        return "The password needs 10 to 64 characters."
    if not _PASSWORD.match(password):
        return "Use only letters, digits and punctuation that can be typed on a US keyboard."
    return ""


def _retry_after(resp: Response, data: dict) -> int | None:
    for value in (resp.headers.get("Retry-After"), data.get("retry_after")):
        try:
            seconds = int(value)  # type: ignore[arg-type]
        except (TypeError, ValueError):
            continue
        if seconds > 0:
            return seconds
    return None


def setup(host: str, password: str, code: str | None = None, name: str | None = None) -> tuple[str, str]:
    """Set the admin password on a new camera and get its first token.

    Proof is the setup code, or (code None) a BOOT press on the camera in
    the last 2 minutes. Returns (camera id, token). Raises CameraError with
    a short `code` for the UI: code, boot, rate_limited, password,
    old_firmware, or none. The password and code never appear in a message.
    """
    payload = {"password": password, "token_name": name or token_name()}
    if code is not None:
        payload["code"] = code
    resp = request(host, "/api/v1/setup", method="POST", body=json.dumps(payload).encode(),
                   content_type="application/json")
    payload.clear()
    try:
        data = json.loads(resp.body) if resp.body else {}
    except ValueError:
        data = {}
    if not isinstance(data, dict):
        data = {}
    error = data.get("error")
    if resp.status == 200 and data.get("ok") is True:
        camera_id = str(data.get("id", ""))
        token = str(data.get("token", ""))
        if not is_token(token):
            # Firmware that sets the password but makes no token: log in once.
            token = create_token(host, password, name)
        return camera_id, token
    if resp.status in (404, 405):
        raise CameraError(
            "This camera's firmware has no setup from the app. Update the firmware, "
            "or finish setup on the camera's own /setup page.", status=502, code="old_firmware")
    if resp.status == 403 and error == "boot":
        raise CameraError(
            "The camera has not seen a BOOT press in the last 2 minutes. Press and release BOOT "
            "on the camera (not RST), then try again within 2 minutes.", status=403, code="boot")
    if resp.status == 403:
        raise CameraError(
            "The camera did not accept that setup code. It may be mistyped, more than 30 minutes "
            "old, already used, or cancelled after 5 wrong tries. Run Wi-Fi setup again for a new "
            "link, or use the BOOT button instead.", status=403, code="code")
    if resp.status == 429:
        wait = _retry_after(resp, data)
        when = f"Wait {wait} seconds and try again." if wait else "Wait a little and try again."
        raise CameraError("Too many tries. " + when, status=429, code="rate_limited")
    if resp.status == 400 and error == "password":
        raise CameraError("The camera refused that password. It needs 10 to 64 characters and no spaces.",
                          status=400, code="password")
    if resp.status == 500:
        raise CameraError("The camera could not save the password. Nothing changed; try again.")
    raise CameraError(f"The camera answered HTTP {resp.status} to setup.")


# ---- camera settings after setup ------------------------------------------

def write_settings(host: str, token: str, values: dict) -> bool:
    """Save name and time zone on the camera with `POST /api/v1/settings`.
    False if the firmware is older and has no settings API.

    The camera takes only the zones `GET /api/v1/timezones` lists; any other
    `tz` is refused with 400 and nothing changes.
    """
    resp = request(host, "/api/v1/settings", token=token, method="POST",
                   body=json.dumps(values).encode(), content_type="application/json")
    if resp.status in (404, 405, 501):
        return False
    if resp.status in (200, 204):
        return True
    if resp.status == 401:
        raise CameraError("The camera did not accept this computer's token.", status=401)
    if resp.status == 400:
        try:
            data = json.loads(resp.body) if resp.body else {}
        except ValueError:
            data = {}
        field_name = data.get("field") if isinstance(data, dict) else None
        if field_name == "tz":
            raise CameraError(f"The camera does not know the time zone {values.get('tz')}. "
                              "Pick one from the list.", status=400, code="tz")
        if field_name == "name":
            raise CameraError("The camera refused that name.", status=400, code="name")
    raise CameraError(f"The camera answered HTTP {resp.status} when saving settings.", status=resp.status)


# ---- recorded video (Timeline, A-9) ----------------------------------------

def open_stream(host: str, path: str, token: str, timeout: float = 30.0):
    """GET a long response (a clip) without reading it all. Returns the open
    urllib response; the caller reads and closes it. HTTP errors and network
    failures raise CameraError; 401 has status 401."""
    req = urllib.request.Request(f"http://{host}{path}")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        return urllib.request.urlopen(req, timeout=timeout)
    except urllib.error.HTTPError as exc:
        exc.close()
        if exc.code == 401:
            raise CameraError("The camera did not accept this computer's token.", status=401) from None
        if exc.code == 400:
            raise CameraError("The camera did not accept that time range.", status=400) from None
        if exc.code == 404:
            raise CameraError("The camera has no pictures in that range.", status=404) from None
        if exc.code == 503:
            raise CameraError("The camera could not read its SD card.") from None
        raise CameraError(f"The camera answered HTTP {exc.code}.") from None
    except (urllib.error.URLError, TimeoutError, OSError):
        raise CameraError(f"Could not reach the camera at {host}.") from None


class JpegSplitter:
    """Split the camera's clip body into JPEGs.

    `clip.mjpg` is a run of complete JPEGs with no multipart boundaries
    (privacy_httpd.c sends one chunk per masked frame). A frame ends at an
    EOI marker (FF D9) followed by the next SOI (FF D8) or the end of the
    stream; inside entropy-coded data 0xFF is always stuffed, so FF D9
    appears only as a marker in the camera's baseline JPEGs.
    """

    MAX_FRAME = 400 * 1024

    def __init__(self) -> None:
        self._buf = bytearray()

    def feed(self, data: bytes) -> list[bytes]:
        self._buf += data
        out = []
        while True:
            start = self._buf.find(b"\xff\xd8")
            if start < 0:
                self._buf.clear()
                break
            if start:
                del self._buf[:start]
            end = self._buf.find(b"\xff\xd9\xff\xd8", 2)
            if end < 0:
                if len(self._buf) > self.MAX_FRAME:
                    del self._buf[:2]  # not a frame we can use; look for the next one
                    continue
                break
            out.append(bytes(self._buf[:end + 2]))
            del self._buf[:end + 2]
        return out

    def finish(self) -> list[bytes]:
        buf = bytes(self._buf)
        self._buf.clear()
        if buf.startswith(b"\xff\xd8") and buf.endswith(b"\xff\xd9"):
            return [buf]
        return []
