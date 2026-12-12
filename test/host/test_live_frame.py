"""Host checks for the shared masked live frame (requirement P-5)."""

from __future__ import annotations

from cbuild import build_and_run


def test_live_frame_cache(tmp_path):
    build_and_run(
        tmp_path,
        "test_live_frame_bin",
        ["test/host/c/test_live_frame.c", "firmware/components/privacy/live_frame.c"],
        ["firmware/components/privacy/include"],
    )
