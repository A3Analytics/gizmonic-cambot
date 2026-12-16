#!/usr/bin/env python3
"""Package a built firmware into the files a GitHub Release carries.

Reads BUILD_DIR/flasher_args.json from an ESP-IDF build and writes to OUT_DIR:

  cambot-esp32s3-merged.bin            every image in one file, flash at 0x0
                                       (a first install: erases the settings)
  cambot-esp32s3-bootloader.bin        the separate images, for esptool users
  cambot-esp32s3-partition-table.bin   who flash part by part (offsets in
  cambot-esp32s3-ota-data-initial.bin  flash_args)
  cambot-esp32s3-app.bin
  flash_args                           esptool.py write_flash @flash_args
                                       (an update: keeps the settings)
  manifest.json                        ESP Web Tools manifest (browser flasher)
  LICENSE.txt                          Cambot's own license (Apache-2.0)
  THIRD_PARTY_NOTICES.txt              licenses of the libraries in the images
                                       (third_party_notices.py)
  SHA256SUMS                           sha256sum -c SHA256SUMS

The merged image is padded with 0xFF between the images, and the NVS
partition lies in one of those gaps, so flashing it clears the camera's Wi-Fi,
password, tokens and settings. The separate images leave NVS alone, so the
manifest lists those: the browser flasher can then update a camera without
resetting it.

The names carry no version, so .../releases/latest/download/<name> stays
stable. The version is in the tag, in manifest.json, and in the app image.

It refuses to package an app whose embedded version (esp_app_desc_t.version,
what the camera reports) differs from --version, so a release never reports
a git hash or a -dirty suffix.

Usage: package_release.py BUILD_DIR --version v0.1.0 --out OUT_DIR
Run it inside an ESP-IDF environment (it runs esptool from the same Python).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

PREFIX = "cambot-esp32s3"
MERGED = f"{PREFIX}-merged.bin"
LICENSE = Path(__file__).resolve().parents[2] / "licenses" / "Apache-2.0.txt"

# flasher_args.json key -> released file name.
ROLES = {
    "bootloader": f"{PREFIX}-bootloader.bin",
    "partition-table": f"{PREFIX}-partition-table.bin",
    "otadata": f"{PREFIX}-ota-data-initial.bin",
    "app": f"{PREFIX}-app.bin",
}

# Tags look like v0.1.0 or v0.1.0-rc.1. esp_app_desc_t.version holds 31
# characters and a terminating NUL.
VERSION_RE = re.compile(r"^v\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?$")
VERSION_MAX = 31

# esp_app_desc_t follows the 24-byte image header and the first 8-byte
# segment header. Its version field starts 16 bytes in.
APP_DESC_OFFSET = 24 + 8
APP_DESC_MAGIC = 0xABCD5432


def app_version(app_bin: Path) -> str:
    data = app_bin.read_bytes()
    desc = data[APP_DESC_OFFSET:APP_DESC_OFFSET + 48]
    if len(desc) < 48 or int.from_bytes(desc[0:4], "little") != APP_DESC_MAGIC:
        raise SystemExit(f"{app_bin}: no esp_app_desc_t where it should be")
    return desc[16:48].split(b"\0", 1)[0].decode("ascii", "replace")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def nvs_kept(parts: list[tuple[int, str]], out: Path) -> None:
    """Fail if a separate image, rounded up to whole 4 KB sectors, touches NVS."""
    table = next((out / name).read_bytes() for _, name in parts if name == ROLES["partition-table"])
    for i in range(0, len(table), 32):
        magic, ptype, subtype, start, size = struct.unpack_from("<HBBII", table, i)
        if magic != 0x50AA:
            break
        if (ptype, subtype) == (1, 2):  # data, nvs
            for off, name in parts:
                end = -(-(off + (out / name).stat().st_size) // 4096) * 4096
                if off < start + size and end > start:
                    raise SystemExit(f"{name} at {hex(off)} would overwrite NVS at {hex(start)}")
            return
    raise SystemExit("no NVS partition in the partition table")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("build_dir", type=Path)
    ap.add_argument("--version", required=True, help="release tag, e.g. v0.1.0")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    version = args.version
    if not VERSION_RE.match(version) or len(version) > VERSION_MAX:
        raise SystemExit(f"version {version!r} is not vMAJOR.MINOR.PATCH[-suffix] of at most {VERSION_MAX} characters")

    flasher = json.loads((args.build_dir / "flasher_args.json").read_text())
    settings = flasher["flash_settings"]
    chip = flasher["extra_esptool_args"]["chip"]

    missing = [role for role in ROLES if role not in flasher]
    if missing:
        raise SystemExit(f"flasher_args.json has no {', '.join(missing)}; is this an OTA partition layout?")

    built = app_version(args.build_dir / flasher["app"]["file"])
    if built != version:
        raise SystemExit(f"app reports version {built!r}, expected {version!r}; write firmware/version.txt before building")

    out = args.out
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    parts: list[tuple[int, str]] = []
    for role, name in ROLES.items():
        entry = flasher[role]
        if entry.get("encrypted", "false") != "false":
            raise SystemExit(f"{role} is marked encrypted; release builds are plain images")
        shutil.copyfile(args.build_dir / entry["file"], out / name)
        parts.append((int(entry["offset"], 16), name))
    parts.sort()

    flash_opts = [
        "--flash_mode", settings["flash_mode"],
        "--flash_freq", settings["flash_freq"],
        "--flash_size", settings["flash_size"],
    ]
    offsets = [arg for off, name in parts for arg in (hex(off), name)]

    subprocess.run(
        [sys.executable, "-m", "esptool", "--chip", chip, "merge_bin",
         "-o", MERGED, *flash_opts, *offsets],
        cwd=out, check=True,
    )

    (out / "flash_args").write_text(
        " ".join(flash_opts) + "\n" + "".join(f"{hex(off)} {name}\n" for off, name in parts)
    )

    nvs_kept(parts, out)
    manifest = {
        "name": "Cambot",
        "version": version,
        # A first install from a browser starts clean: an old partition
        # table or stale NVS from another firmware would otherwise survive.
        "new_install_prompt_erase": True,
        "builds": [
            {
                "chipFamily": "ESP32-S3",
                # Relative to the manifest's own URL, so the setup page can
                # host the files wherever it serves them from. Not the merged
                # image, which would erase the settings on every update.
                "parts": [{"path": name, "offset": off} for off, name in parts],
            }
        ],
    }
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    shutil.copyfile(LICENSE, out / "LICENSE.txt")
    import third_party_notices  # beside this script

    (out / "THIRD_PARTY_NOTICES.txt").write_text(third_party_notices.notices(args.build_dir), encoding="utf-8")

    files = sorted(p.name for p in out.iterdir())
    (out / "SHA256SUMS").write_text("".join(f"{sha256(out / n)}  {n}\n" for n in files))

    for name in files + ["SHA256SUMS"]:
        print(f"{(out / name).stat().st_size:>10}  {name}")
    print(f"packaged {version} for {chip} in {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
