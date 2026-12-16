"""package_release.py must never list an image that overwrites NVS."""

import importlib.util
import struct
from pathlib import Path

import pytest

TOOL = Path(__file__).resolve().parents[2] / "firmware" / "tools" / "package_release.py"
spec = importlib.util.spec_from_file_location("package_release", TOOL)
package_release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package_release)


def release(tmp_path, table_size):
    """An image at 0x8000, and NVS at 0x9000 as in partitions.csv."""
    name = package_release.ROLES["partition-table"]
    entry = struct.pack("<HBBII16sI", 0x50AA, 1, 2, 0x9000, 0x10000, b"nvs", 0)
    (tmp_path / name).write_bytes(entry.ljust(table_size, b"\xff"))
    (tmp_path / "ota.bin").write_bytes(b"\xff" * 0x2000)
    return [(0x8000, name), (0x19000, "ota.bin")]


def test_images_around_nvs_are_accepted(tmp_path):
    package_release.nvs_kept(release(tmp_path, 0xC00), tmp_path)


def test_an_image_that_reaches_nvs_is_refused(tmp_path):
    with pytest.raises(SystemExit, match="would overwrite NVS"):
        package_release.nvs_kept(release(tmp_path, 0x1001), tmp_path)
