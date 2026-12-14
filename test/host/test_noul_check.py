"""Host checks for the watch question ("noul") field rules (P-1)."""

from __future__ import annotations

from cbuild import build_and_run


def test_noul_field_rules(tmp_path):
    build_and_run(
        tmp_path,
        "test_noul_check_bin",
        ["test/host/c/test_noul_check.c", "firmware/components/index/noul_check.c"],
        ["firmware/components/index/include"],
    )
