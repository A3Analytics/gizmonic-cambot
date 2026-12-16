"""The camera's real time parser, which the fake cameras only imitate."""

from __future__ import annotations

from pathlib import Path

from cbuild import build_and_run


def test_every_advertised_time_form_is_accepted(tmp_path):
    build_and_run(tmp_path, "test_clock_bin",
                  ["test/host/c/test_clock.c", "firmware/components/recorder/cambot_clock.c"],
                  ["firmware/components/recorder/include"])


def test_tool_descriptions_still_offer_now():
    """If this wording changes, change the forms checked in test_clock.c."""
    assert "ISO 8601 UTC or now" in Path("firmware/components/recorder/recorder_http.c").read_text()
