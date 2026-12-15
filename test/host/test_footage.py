"""Finding recorded frames by time, on a card built in a temporary folder."""

from __future__ import annotations

from cbuild import build_and_run


def test_lookup_opens_only_nearby_files_and_reports_card_errors(tmp_path, monkeypatch):
    monkeypatch.setenv("CAMBOT_TEST_CARD", str(tmp_path))
    build_and_run(
        tmp_path,
        "test_footage_bin",
        ["test/host/c/test_footage.c", "firmware/components/store/footage.c", "firmware/components/store/idx.c"],
        ["firmware/components/store/include"],
    )
