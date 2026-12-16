"""The browser setup page: its logic against a pretend board (node), and the
companion serving it and taking over after Wi-Fi setup."""

from __future__ import annotations

import hashlib
import json
import re
import shutil
import subprocess
from pathlib import Path

import pytest

from test_companion import companion, call, fake_camera, new_camera  # noqa: F401

HERE = Path(__file__).parent
SETUP = HERE.parent.parent / "companion" / "src" / "cambot" / "static" / "setup"


@pytest.mark.skipif(shutil.which("node") is None, reason="needs node")
def test_setup_page_logic():
    done = subprocess.run(["node", "--test", str(HERE / "setup_page.test.js")],
                          capture_output=True, text=True, timeout=180)
    assert done.returncode == 0, done.stdout + done.stderr


def test_bundle_loads_nothing_from_other_sites_or_absolute_paths():
    """It has to work from any folder of any site (S-11)."""
    for path in [*SETUP.glob("*.js"), SETUP / "index.html", SETUP / "setup.css"]:
        text = path.read_text()
        loads = re.findall(r"""(?:from |import\(|src=|url\(|rel="stylesheet" href=)["']?([^"')\s>]+)""", text)
        assert all(not re.match(r"(https?:)?/", ref) for ref in loads), (path.name, loads)


def test_vendored_code_is_the_recorded_one():
    readme = (SETUP / "vendor" / "README.md").read_text()
    for name, digest in re.findall(r"`(\S+\.js)` \|.*SHA-256 `([0-9a-f]{64})`", readme):
        assert hashlib.sha256((SETUP / "vendor" / name).read_bytes()).hexdigest() == digest
        assert name in (SETUP / "page.js").read_text()


# ---- served by the companion ----------------------------------------------

@pytest.mark.parametrize("path,kind", [
    ("/setup/", "text/html"),
    ("/setup/page.js", "text/javascript"),
    ("/setup/setup.css", "text/css"),
    ("/setup/vendor/esptool-js-0.7.1.js", "text/javascript"),
])
def test_companion_serves_the_bundle(companion, path, kind):
    status, body, headers = call(companion, path, client=False)
    assert status == 200 and body
    assert headers["Content-Type"] == kind + "; charset=utf-8"


def test_companion_protects_the_setup_page(companion):
    _, _, headers = call(companion, "/setup/", client=False)
    policy = headers["Content-Security-Policy"]
    assert "script-src 'self'" in policy and "frame-ancestors 'none'" in policy


def test_setup_without_a_slash_redirects(companion):
    _, body, _ = call(companion, "/setup", client=False)  # urllib follows it
    assert b"Set up a Cambot" in body


@pytest.mark.parametrize("path", ["/setup/nope.js", "/setup/../server.py", "/setup/vendor/../../app.js",
                                  "/setup/%2e%2e/app.js", "/setup/vendor", "/static/setup/page.js"])
def test_nothing_else_is_served(companion, path):
    assert call(companion, path, client=False)[0] == 404


def test_firmware_is_served_from_the_package(companion, monkeypatch, tmp_path):
    static = tmp_path / "static" / "setup" / "firmware"
    static.mkdir(parents=True)
    (static / "manifest.json").write_text("{}")
    (static / "fw.bin").write_bytes(b"\xe9")
    monkeypatch.setattr("cambot.server.resources.files", lambda _: tmp_path)
    assert call(companion, "/setup/firmware/manifest.json", client=False)[2]["Content-Type"] == "application/json"
    assert call(companion, "/setup/firmware/fw.bin", client=False)[1] == b"\xe9"


# ---- after Wi-Fi setup ------------------------------------------------------

def probe(companion, host, **kwargs):
    status, body, _ = call(companion, f"/api/probe?host={host}", **kwargs)
    return status, json.loads(body)


def test_probe_new_camera(companion, new_camera):
    status, data = probe(companion, new_camera)
    assert status == 200
    assert (data["id"], data["configured"], data["saved"]) == ("cambot-ab12", False, False)


def test_probe_saved_camera(companion, fake_camera):
    call(companion, "/api/cameras", "POST", {"host": fake_camera, "password": "fake-camera-password"})
    _, data = probe(companion, fake_camera)
    assert (data["configured"], data["saved"]) == (True, True)


def test_probe_refusals(companion):
    assert probe(companion, "http://10.0.0.5/x")[0] == 400
    assert probe(companion, "127.0.0.1:9")[0] == 502
    assert probe(companion, "127.0.0.1:9", client=False)[0] == 403
