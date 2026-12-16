"""third_party_notices.py must stop a release that links unreviewed code."""

import importlib.util
import sys
from pathlib import Path

import pytest

TOOL = Path(__file__).resolve().parents[2] / "firmware" / "tools" / "third_party_notices.py"
spec = importlib.util.spec_from_file_location("third_party_notices", TOOL)
tpn = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = tpn  # dataclasses look the module up
spec.loader.exec_module(tpn)

MAP = """
 .text.gone     0x42000000       0x10 esp-idf/dropped/libdropped.a(a.c.obj)
Linker script and memory map
 .text.lwip     0x42000010       0x20 esp-idf/lwip/liblwip.a(dns.c.obj)
 .text.phy
                0x42000030       0x20 /opt/esp/idf/components/esp_phy/lib/esp32s3/libphy.a(phy.o)
 .text.empty    0x42000050        0x0 esp-idf/empty/libempty.a(a.c.obj)
 .debug_info    0x00000000       0x99 esp-idf/debug/libdebug.a(a.c.obj)
"""


def source(tmp_path, text):
    file = tmp_path / "a.c"
    file.write_text(text)
    return {("new", "a.c.obj"): [file]}


def test_only_code_that_takes_up_space_counts():
    assert tpn.linked_in(MAP) == {("lwip", "dns.c.obj"), ("libphy.a", "phy.o")}


@pytest.mark.parametrize("where, kind", [("vendor__new", {"vendor__new": "managed"}), ("libnew.a", {})])
def test_a_new_managed_component_or_prebuilt_library_is_refused(where, kind):
    with pytest.raises(SystemExit, match=where):
        tpn.check({(where, "a.o")}, {}, kind)


@pytest.mark.parametrize("text", [
    "/* Copyright (c) 2020 Someone Else */\n",
    "/*\n * SPDX-FileCopyrightText: 2024 Espressif Systems\n * SPDX-License-Identifier: GPL-2.0-only\n */\n",
])
def test_other_peoples_code_in_a_new_esp_idf_component_is_refused(tmp_path, text):
    with pytest.raises(SystemExit, match="new: a.c"):
        tpn.check({("new", "a.c.obj")}, source(tmp_path, text), {"new": "idf"})


def test_a_source_under_a_folder_called_esp_idf_is_found():
    command = "gcc -o esp-idf/mbedtls/library/x.dir/home/me/esp-idf/components/mbedtls/port/a.c.obj -c a.c"
    assert list(tpn.sources([{"command": command, "file": "/a.c"}])) == [("mbedtls", "a.c.obj")]


def test_an_object_whose_source_cannot_be_read_is_refused():
    with pytest.raises(SystemExit, match="source file not found"):
        tpn.check({("new", "a.c.obj")}, {}, {"new": "idf"})


def test_espressifs_own_code_and_ours_are_accepted(tmp_path):
    src = source(tmp_path, "/*\n * SPDX-FileCopyrightText: 2024 Espressif Systems\n * SPDX-License-Identifier: Apache-2.0\n */\n")
    tpn.check({("new", "a.c.obj"), ("recorder", "r.c.obj")}, src, {"new": "idf", "recorder": "ours"})


def test_the_header_is_the_first_comment_without_its_marks():
    text = "/*\n * Copyright (c) 2006 A\n *\n * Permission is granted.\n */\n\n#include <a.h>\n/* not this */\n"
    assert tpn.header(text) == "Copyright (c) 2006 A\n\nPermission is granted."
    assert tpn.header("// Copyright (c) 2016, B\n// 1. Keep this.\nint x; // no\n") == "Copyright (c) 2016, B\n1. Keep this."


def test_every_part_has_a_license_text_or_says_where_it_is():
    for part in tpn.COMPONENTS:
        assert part.texts or "https://" in part.note, part.name
