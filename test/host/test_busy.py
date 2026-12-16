"""Host checks for the live view giving way to slow requests (cambot_busy)."""

from __future__ import annotations

from cbuild import build_and_run


def test_busy_preempts_live_view(tmp_path):
    build_and_run(
        tmp_path,
        "test_busy_bin",
        ["test/host/c/test_busy.c", "firmware/components/httpwork/busy.c"],
        ["firmware/components/httpwork/include"],
    )
