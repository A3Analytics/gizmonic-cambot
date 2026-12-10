"""Host checks for the unchanged-frame test in the privacy component."""

from __future__ import annotations

from cbuild import build_and_run


def test_scene_grid(tmp_path):
    build_and_run(
        tmp_path,
        "test_scene_bin",
        ["test/host/c/test_scene.c", "firmware/components/privacy/scene.c"],
        ["firmware/components/privacy"],
    )
