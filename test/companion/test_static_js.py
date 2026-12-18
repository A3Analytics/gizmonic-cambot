"""The companion page's scripts: an <img> is never on the page without a picture."""

from __future__ import annotations

import re
import shutil
import subprocess
from pathlib import Path

import pytest

HERE = Path(__file__).parent
STATIC = HERE.parent.parent / "companion" / "src" / "cambot" / "static"


def test_camera_images_start_hidden_and_go_through_picture_js():
    tags = re.findall(r"<img\b[^>]*>", (STATIC / "index.html").read_text())
    assert len(tags) == 2 and all(" hidden" in tag for tag in tags), tags
    for name in ("app.js", "player.js", "timeline.js", "examples.js"):
        assert ".src = " not in (STATIC / name).read_text(), f"{name} must use Picture"


@pytest.mark.skipif(shutil.which("node") is None, reason="needs node")
@pytest.mark.parametrize("script", [
    "timeline_picture.test.js",
    "timeline_motion.test.js",
    "player.test.js",
    "masking.test.js",
    "connect.test.js",
    "scene.test.js",
    "examples.test.js",
])
def test_page_script(script):
    done = subprocess.run(["node", str(HERE / script)], capture_output=True, text=True, timeout=60)
    assert done.returncode == 0, done.stdout + done.stderr
