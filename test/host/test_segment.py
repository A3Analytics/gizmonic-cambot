"""Appending to a minute that a restart cut short, at every cut length."""

from __future__ import annotations

from cbuild import build_and_run


def test_cut_minute_stays_readable_after_more_is_recorded(tmp_path, monkeypatch):
    monkeypatch.setenv("CAMBOT_TEST_CARD", str(tmp_path))
    build_and_run(
        tmp_path,
        "test_segment_bin",
        [
            "test/host/c/test_segment.c",
            "firmware/components/store/segment.c",
            "firmware/components/store/footage.c",
            "firmware/components/store/idx.c",
        ],
        ["firmware/components/store/include"],
    )
