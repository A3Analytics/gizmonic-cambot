"""Host checks for the Improv serial packet codec."""

from __future__ import annotations

from cbuild import build_and_run


def test_improv_codec(tmp_path):
    build_and_run(
        tmp_path,
        "test_improv_bin",
        ["test/host/c/test_improv.c", "firmware/components/improv/improv.c"],
        ["firmware/components/improv/include"],
    )
