"""Host checks for the camera's time zone table: shape in C, and every rule
agrees with the host's zoneinfo for a summer and a winter instant."""

from __future__ import annotations

import os
import subprocess
import time
from datetime import datetime, timezone
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

import pytest

from cbuild import build_and_run

SOURCES = ["test/host/c/test_tz.c", "firmware/components/timebase/tz.c"]
INCLUDES = ["firmware/components/timebase/include"]


def test_tz_table(tmp_path):
    build_and_run(tmp_path, "test_tz_bin", SOURCES, INCLUDES)


def _posix_offset(rule: str, when: int) -> int:
    """UTC offset in seconds the C library gives for rule at when."""
    old = os.environ.get("TZ")
    os.environ["TZ"] = rule
    time.tzset()
    try:
        return time.localtime(when).tm_gmtoff
    finally:
        if old is None:
            os.environ.pop("TZ", None)
        else:
            os.environ["TZ"] = old
        time.tzset()


def test_tz_rules_match_zoneinfo(tmp_path):
    build_and_run(tmp_path, "test_tz_bin", SOURCES, INCLUDES)
    out = subprocess.check_output([str(tmp_path / "test_tz_bin"), "dump"], text=True)
    instants = [
        datetime(2027, 1, 15, 12, tzinfo=timezone.utc),
        datetime(2027, 7, 15, 12, tzinfo=timezone.utc),
    ]
    # Rules that changed in late 2026; a host with older tzdata disagrees.
    recent = {"America/Vancouver", "America/Edmonton"}
    checked = 0
    for line in out.splitlines():
        name, rule = line.split("\t")
        if name in recent:
            continue
        try:
            zone = ZoneInfo(name)
        except ZoneInfoNotFoundError:
            continue
        for instant in instants:
            want = int(instant.astimezone(zone).utcoffset().total_seconds())
            got = _posix_offset(rule, int(instant.timestamp()))
            assert got == want, f"{name} {rule} at {instant}: {got} != {want}"
        checked += 1
    if checked == 0:
        pytest.skip("no zoneinfo database on this host")
