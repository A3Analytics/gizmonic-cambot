"""Host checks for the camera settings core (firmware/components/config)."""

from __future__ import annotations

from cbuild import build_and_run


def test_config_core(tmp_path):
    build_and_run(
        tmp_path,
        "test_config_bin",
        ["test/host/c/test_config.c", "firmware/components/config/cambot_config.c"],
        ["firmware/components/config/include"],
    )
