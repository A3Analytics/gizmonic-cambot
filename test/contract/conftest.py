"""Contract suite: checks a live camera against docs/api/camera-openapi.yaml.

Runs only when CAMBOT_HOST is set (an IP or name, optionally with :port). The
API token comes from CAMBOT_TOKEN, else from the companion's token store keyed
by the id /api/v1/ping returns. The login checks also need the admin password
in CAMBOT_PASSWORD; without it they skip. Secrets are never printed: requests
go through Camera, which keeps them out of reprs and assertion messages.
"""

from __future__ import annotations

import json
import os
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path

import pytest

SPEC_PATH = Path(__file__).resolve().parents[2] / "docs" / "api" / "camera-openapi.yaml"


def pytest_collection_modifyitems(config, items):
    if os.environ.get("CAMBOT_HOST"):
        return
    skip = pytest.mark.skip(reason="set CAMBOT_HOST to run the contract suite against a camera")
    for item in items:
        if "test/contract" in str(item.fspath).replace(os.sep, "/"):
            item.add_marker(skip)


@dataclass
class Reply:
    status: int
    headers: dict
    body: bytes

    def json(self):
        return json.loads(self.body)


@dataclass
class Camera:
    base: str
    _token: str = field(default="", repr=False)

    def with_token(self, token: str) -> "Camera":
        return Camera(self.base, token)

    def request(self, method: str, path: str, body=None, auth: bool = True, content_type: str = "") -> Reply:
        """body: JSON for a dict or list, sent as it is for bytes (with content_type)."""
        raw = isinstance(body, (bytes, bytearray))
        data = None if body is None else bytes(body) if raw else json.dumps(body).encode()
        req = urllib.request.Request(self.base + path, data=data, method=method)
        if data is not None:
            req.add_header("Content-Type", content_type or ("application/octet-stream" if raw else "application/json"))
        if auth and self._token:
            req.add_header("Authorization", "Bearer " + self._token)
        try:
            with urllib.request.urlopen(req, timeout=15) as resp:
                return Reply(resp.status, {k.lower(): v for k, v in resp.headers.items()}, resp.read())
        except urllib.error.HTTPError as err:
            return Reply(err.code, {k.lower(): v for k, v in err.headers.items()}, err.read())


def _stored_token(camera_id: str) -> str:
    try:
        from cambot.store import CameraStore

        return CameraStore().token(camera_id) or ""
    except Exception:
        return ""


@pytest.fixture(scope="session")
def spec():
    yaml = pytest.importorskip("yaml")
    return yaml.safe_load(SPEC_PATH.read_text())


@pytest.fixture(scope="session")
def validate(spec):
    jsonschema = pytest.importorskip("jsonschema")

    def check(body, name):
        schema = dict(spec["components"]["schemas"][name], components=spec["components"])
        jsonschema.validate(body, schema, cls=jsonschema.Draft202012Validator)

    return check


@pytest.fixture(scope="session")
def camera():
    host = os.environ["CAMBOT_HOST"]
    cam = Camera(host if host.startswith("http") else "http://" + host)
    ping = cam.request("GET", "/api/v1/ping", auth=False)
    assert ping.status == 200, "camera did not answer /api/v1/ping"
    cam._token = os.environ.get("CAMBOT_TOKEN") or _stored_token(ping.json()["id"])
    return cam


@pytest.fixture(scope="session")
def authed(camera):
    if not camera._token:
        pytest.skip("no API token: set CAMBOT_TOKEN or save the camera in the cambot app")
    return camera


@dataclass
class Secret:
    """Holds a secret without letting it reach a repr or an assertion message."""

    value: str = field(repr=False)


@pytest.fixture(scope="session")
def password():
    value = os.environ.get("CAMBOT_PASSWORD", "")
    if not value:
        pytest.skip("set CAMBOT_PASSWORD (the camera's admin password) to run the login checks")
    return Secret(value)
