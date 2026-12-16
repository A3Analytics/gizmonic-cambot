#!/usr/bin/env python3
"""Write THIRD_PARTY_NOTICES.txt for a built firmware.

Usage: third_party_notices.py BUILD_DIR [--out FILE]

The linker maps of the app and the bootloader say which libraries are in the
binaries. COMPONENTS below says what license each third-party part has and
where its text is, in ESP-IDF, managed_components/ or the toolchain. The texts
are copied from there, so they match the versions that were built.

It fails when the firmware links something that nobody has looked at yet:
  - a managed component or a prebuilt library that COMPONENTS does not name
  - an ESP-IDF source file with another copyright holder or license, in a
    component that COMPONENTS does not name
Read that code's license, then add an entry here.

CI runs it on the release build; package_release.py puts the file in a release.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

MIT = """Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""

_BSD_HEAD = """Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
"""
_BSD_THIRD = """3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.
"""
_BSD_TAIL = """
THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."""
BSD2 = _BSD_HEAD + _BSD_TAIL
BSD3 = _BSD_HEAD + _BSD_THIRD + _BSD_TAIL


@dataclass(frozen=True)
class Part:
    name: str
    license: str
    # Component names, or archive names ("libphy.a"), that hold it. It is
    # listed when the firmware links one of them.
    within: tuple[str, ...]
    # "idf:", "managed:" or "tools:" and a path: the whole file, or with
    # "#header" its leading comment. Anything else is the text itself.
    texts: tuple[str, ...]
    copyright: tuple[str, ...] = ()
    note: str = ""
    # Also list the copyright lines in the linked sources of these components.
    holders: tuple[str, ...] = ()


TOOLS = "tools:share/licenses/"
COMPONENTS = (
    Part("ESP-IDF", "Apache-2.0", ("esp_system",), ("idf:LICENSE",),
         ("Copyright 2015-2026 Espressif Systems (Shanghai) CO LTD",),
         "Parts of ESP-IDF that come from other projects are listed on their own below."),
    Part("Espressif Wi-Fi and PHY libraries", "Apache-2.0",
         ("libnet80211.a", "libpp.a", "libcore.a", "libespnow.a", "libphy.a"),
         ("idf:components/esp_wifi/lib/LICENSE", "idf:components/esp_phy/lib/LICENSE"),
         ("Copyright (C) 2015-2016 Espressif Systems",),
         "Distributed by Espressif as binary libraries."),
    Part("FreeBSD net80211 (in the Wi-Fi libraries)", "BSD-2-Clause", ("libnet80211.a",), (BSD2,),
         ("Copyright (C) 2004-2008 Sam Leffler, Errno Consulting",)),
    Part("FreeRTOS", "MIT", ("freertos",), ("idf:components/freertos/FreeRTOS-Kernel/LICENSE.md",),
         holders=("freertos",)),
    Part("Xtensa RTOS port and HAL", "MIT", ("xtensa", "freertos", "libxt_hal.a"),
         ("idf:components/xtensa/xtensa_intr.c#header",),
         ("Copyright (c) 2003, 2006, 2010 Tensilica Inc.",
          "Copyright (c) 1999-2015 Cadence Design Systems, Inc."), holders=("xtensa",)),
    Part("lwIP", "BSD-3-Clause", ("lwip", "esp_netif"), ("idf:components/lwip/lwip/COPYING",),
         holders=("lwip", "esp_netif")),
    Part("wpa_supplicant", "BSD-3-Clause", ("wpa_supplicant",), (BSD3,),
         ("Copyright (c) 2002-2022, Jouni Malinen <j@w1.fi> and contributors",), holders=("wpa_supplicant",)),
    Part("Mbed TLS", "Apache-2.0 (chosen from Apache-2.0 OR GPL-2.0-or-later)", ("mbedtls",),
         ("idf:LICENSE",), ("Copyright The Mbed TLS Contributors",), holders=("mbedtls",)),
    Part("CA certificates", "MPL-2.0", ("mbedtls",), (),
         note="The list of certificate authorities comes from Mozilla, under the Mozilla Public\n"
              "License 2.0: https://www.mozilla.org/MPL/2.0/\n"
              "Its source form is components/mbedtls/esp_crt_bundle/cacrt_all.pem in ESP-IDF\n"
              "(https://github.com/espressif/esp-idf), made from Mozilla's certdata.txt by\n"
              "https://curl.se/docs/caextract.html"),
    Part("FatFs", "BSD-style (FatFs license)", ("fatfs",), ("idf:components/fatfs/src/ff.c#header",),
         holders=("fatfs",)),
    Part("OpenBSD SD/MMC driver", "ISC", ("sdmmc",), ("idf:components/sdmmc/sdmmc_common.c#header",),
         holders=("sdmmc",)),
    Part("TLSF allocator", "BSD-3-Clause", ("heap",), (BSD3,), ("Copyright (c) 2006-2016 Matthew Conte",),
         holders=("heap",)),
    Part("UBSAN runtime", "BSD-2-Clause", ("esp_system",), ("idf:components/esp_system/ubsan.c#header",),
         holders=("esp_system",)),
    Part("cJSON", "MIT", ("json",), ("idf:components/json/cJSON/LICENSE",)),
    Part("HTTP Parser", "MIT", ("http_parser",), ("idf:components/http_parser/LICENSE.txt",)),
    Part("Newlib (C library)", "BSD and similar", ("libc.a", "libm.a"),
         (TOOLS + "newlib/COPYING.NEWLIB",)),
    Part("GCC runtime libraries (libgcc, libstdc++)", "GPL-3.0-or-later WITH GCC-exception-3.1",
         ("libgcc.a", "libstdc++.a"), (TOOLS + "gcc/COPYING.RUNTIME",),
         ("Copyright (C) Free Software Foundation, Inc.",),
         "The exception below lets a program that GCC compiled include these libraries\n"
         "under the program's own license."),
    Part("esp32-camera", "Apache-2.0", ("espressif__esp32-camera",),
         ("managed:espressif__esp32-camera/LICENSE",), ("Copyright Espressif Systems (Shanghai) PTE LTD",)),
    Part("OpenMV sensor drivers (in esp32-camera)", "MIT", ("espressif__esp32-camera",), (MIT,),
         ("Copyright (c) 2013/2014 Ibrahim Abdelkader <i.abdalkader@gmail.com>",)),
    Part("esp_jpeg", "Apache-2.0", ("espressif__esp_jpeg",), ("managed:espressif__esp_jpeg/LICENSE",),
         ("Copyright Espressif Systems (Shanghai) CO LTD",)),
    Part("esp_new_jpeg", "Espressif MIT (only for use on Espressif products)", ("libesp_new_jpeg.a",),
         ("managed:espressif__esp_new_jpeg/LICENSE",),
         note="This license allows use on Espressif products only. Cambot runs on an ESP32-S3,\n"
              "which is one. Do not reuse this library on another maker's chip."),
    Part("ESP-DL", "MIT", ("espressif__esp-dl", "libfbs_model.a"), ("managed:espressif__esp-dl/LICENSE",)),
    Part("FlatBuffers (in ESP-DL)", "Apache-2.0", ("libfbs_model.a",), ("idf:LICENSE",),
         ("Copyright Google Inc.",)),
    Part("human_face_detect, with its face detection model", "MIT", ("espressif__human_face_detect",),
         ("managed:espressif__human_face_detect/LICENSE",)),
    Part("mDNS", "Apache-2.0", ("espressif__mdns",), ("managed:espressif__mdns/LICENSE",),
         ("Copyright Espressif Systems (Shanghai) CO LTD",)),
    Part("OpenAI component", "Apache-2.0", ("espressif__openai",), ("managed:espressif__openai/LICENSE",),
         ("Copyright Espressif Systems (Shanghai) CO LTD",)),
)

# Map lines of sections that got an address: address, size, archive(object).
PLACED = re.compile(r"\s0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+\.a)\(([^)\s]+)\)")
FIRST_ADDRESS = 0x3C000000  # flash and RAM; debug sections are placed at 0


def linked_in(map_text: str) -> set[tuple[str, str]]:
    """(component or archive name, object) for everything that takes up space."""
    start = map_text.find("Linker script and memory map")
    if start < 0:
        raise SystemExit("not a linker map")
    found = set()
    for address, size, archive, obj in PLACED.findall(map_text, start):
        if int(address, 16) >= FIRST_ADDRESS and int(size, 16):
            built = re.match(r"(?:.*/)?esp-idf/([^/]+)/.*\.a$", archive)
            prebuilt = archive.startswith("/")
            found.add((built[1] if built and not prebuilt else Path(archive).name, obj))
    return found


def sources(compile_commands: list[dict]) -> dict[tuple[str, str], list[Path]]:
    """(component, object) -> source files."""
    out = defaultdict(list)
    for entry in compile_commands:
        m = re.search(r"-o (?:\S*?/)??esp-idf/([^/\s]+)/(\S+)", entry["command"])
        if m:
            out[m[1], Path(m[2]).name].append(Path(entry["file"]))
    return out


def copyrights(text: str) -> list[str]:
    """Copyright lines at the top of a source file that are not Espressif's."""
    found = re.findall(r"(?:SPDX-FileCopyrightText:|\bCopyright\b(?=\s*(?:\(c\)|\d{4}|The ))|©)[^\n]*", text[:6000], re.I)
    out = []
    for line in found:
        line = re.sub(r"^SPDX-FileCopyrightText:\s*", "Copyright (c) ", line)
        line = re.sub(r"\s+", " ", line.replace("*/", "")).strip(" */")
        line = re.sub(r"^Copyright \(c\) (Copyright|The)", r"Copyright \1", line).replace("Copyright Copyright", "Copyright")
        if "Espressif" not in line:
            out.append(line)
    return out


def foreign(text: str) -> bool:
    """True if a source file says it has another holder or license than ESP-IDF."""
    ids = re.findall(r"SPDX-License-Identifier:\s*([^\n*]+)", text[:6000])
    return bool(copyrights(text)) or any(i.strip() != "Apache-2.0" for i in ids)


def header(text: str) -> str:
    """The comment at the top of a source file, without comment marks."""
    lines = []
    in_block = False
    for line in text.splitlines():
        s = line.strip()
        if not in_block and not s.startswith(("/*", "//")):
            if s or lines:
                break
            continue
        if s.startswith("/*"):
            in_block = True
        closing = in_block and "*/" in s
        if not re.fullmatch(r"/?[*/]?-{10,}[*/]*", s):
            s = re.sub(r"^(/\*+|//+|\*+(?!/)|/(?=\s|$))", "", s)
            lines.append(re.sub(r"\*+/$", "", s).removeprefix(" ").rstrip(" /"))
        if closing:
            in_block = False
    return "\n".join(lines).strip()


def read_text(source: str, roots: dict[str, Path]) -> str:
    scheme, _, rest = source.partition(":")
    if scheme not in roots or "\n" in source:
        return source
    path, _, fragment = rest.partition("#")
    file = roots[scheme] / path
    if not file.is_file():
        raise SystemExit(f"license text not found: {file}")
    text = file.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip("\n")
    if fragment:
        text = header(text)
    if not re.search(r"licen[sc]e|permi(ssion|tted)", text, re.I):
        raise SystemExit(f"no license text in {file}")
    return text


def check(linked: set[tuple[str, str]], src: dict, kind: dict[str, str]) -> dict[str, list[str]]:
    """Fail on anything unreviewed. Returns the copyright lines per component."""
    known = {w for part in COMPONENTS for w in part.within}
    unknown, holders = set(), defaultdict(set)
    for where, obj in sorted(linked):
        where_kind = kind.get(where, "prebuilt")
        if where_kind == "ours":
            continue
        if where_kind != "idf" and where not in known:
            # A prebuilt library that a listed managed component builds around.
            unknown.add(f"{where} ({where_kind})")
        files = src.get((where, obj), [])
        if where_kind == "idf" and not files:
            unknown.add(f"{where}: {obj} (source file not found)")
        for file in files:
            text = file.read_text(encoding="utf-8", errors="replace")
            holders[where].update(copyrights(text))
            if where_kind == "idf" and where not in known and foreign(text):
                unknown.add(f"{where}: {file.name}")
    if unknown:
        raise SystemExit(
            "The firmware links code whose license is not in third_party_notices.py:\n  "
            + "\n  ".join(sorted(unknown)))
    return {k: sorted(v) for k, v in holders.items()}


def render(present: list[Part], holders: dict[str, list[str]], roots: dict[str, Path], idf: str) -> str:
    rule = "=" * 78
    out = [
        "THIRD-PARTY NOTICES",
        "",
        "The Cambot firmware is licensed under Apache-2.0 (LICENSE.txt). Its binaries",
        "also contain the third-party software below, under its own licenses.",
        f"Built with ESP-IDF {idf}.",
        "",
    ]
    out += [f"  {n}. {p.name}: {p.license}" for n, p in enumerate(present, 1)]
    seen: dict[str, str] = {}
    for n, part in enumerate(present, 1):
        out += ["", rule, f"{n}. {part.name}", f"License: {part.license}", rule, ""]
        texts = [read_text(source, roots) for source in part.texts]
        lines = list(part.copyright) + [h for where in part.holders for h in holders.get(where, [])]
        # Once each, and not when the license text below says it.
        once = {re.sub(r"\W+", "", line).lower(): line for line in reversed(lines)}
        lines = [line for line in reversed(once.values()) if not any(line in text for text in texts)]
        if lines:
            out += lines + [""]
        if part.note:
            out += [part.note, ""]
        same = []
        for text in texts:
            key = re.sub(r"\W+", "", text).lower()
            if key not in seen:
                seen[key] = part.name
                out += [text, ""]
            elif seen[key] not in (part.name, *same):
                same.append(seen[key])
                out += [f"The license text is the same as for {seen[key]}, above.", ""]
    return "\n".join(line.rstrip() for line in "\n".join(out).splitlines()) + "\n"


def notices(build_dir: Path) -> str:
    project = json.loads((build_dir / "project_description.json").read_text())
    home, idf = Path(project["project_path"]), Path(project["idf_path"])
    roots = {"idf": idf, "managed": home / "managed_components",
             "tools": Path(project["c_compiler"]).parents[1]}
    kind = {}
    for name, info in project["build_component_info"].items():
        path = Path(info["dir"])
        kind[name] = ("managed" if path.is_relative_to(roots["managed"])
                      else "ours" if path.is_relative_to(home) else "idf")
    linked, src = set(), defaultdict(list)
    for folder, elf in ((build_dir, project["app_elf"]), (build_dir / "bootloader", "bootloader.elf")):
        here = linked_in((folder / elf).with_suffix(".map").read_text(errors="replace"))
        if not here:
            raise SystemExit(f"no linked objects in the map in {folder}")
        # The bootloader is a project of its own, and its main is ESP-IDF's.
        rename = {"main": "bootloader"} if folder != build_dir else {}
        linked |= {(rename.get(where, where), obj) for where, obj in here}
        for (where, obj), files in sources(json.loads((folder / "compile_commands.json").read_text())).items():
            src[rename.get(where, where), obj] += files
    kind.setdefault("bootloader", "idf")
    for where, _ in linked:
        if not where.endswith(".a"):
            kind.setdefault(where, "idf")
    holders = check(linked, src, kind)
    here = {where for where, _ in linked}
    present = [p for p in COMPONENTS if here & set(p.within)]
    version = (re.search(r"idf:\s+source:\s+type: idf\s+version: (\S+)", (home / "dependencies.lock").read_text()) or ["", "?"])[1]
    return render(present, holders, roots, version)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("build_dir", type=Path)
    ap.add_argument("--out", type=Path, help="file to write; without it, only check")
    args = ap.parse_args()
    text = notices(args.build_dir)
    if args.out:
        args.out.write_text(text, encoding="utf-8")
    print(f"third-party notices: {len(text.splitlines())} lines, every linked library is covered")
    return 0


if __name__ == "__main__":
    sys.exit(main())
