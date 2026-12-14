"""Host checks for the clock fallbacks' parsing and decisions (P-4)."""

from __future__ import annotations

from cbuild import build_and_run


def test_timesync_core(tmp_path):
    build_and_run(
        tmp_path,
        "test_timesync_bin",
        ["test/host/c/test_timesync.c", "firmware/components/timebase/timesync.c"],
        ["firmware/components/timebase/include"],
    )
