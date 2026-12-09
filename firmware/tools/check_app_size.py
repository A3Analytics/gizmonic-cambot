#!/usr/bin/env python3
"""Fail if a built app image is too large for its flash slot.

ESP-IDF already refuses an image that does not fit. This check fails earlier,
when the image passes a share of the smallest app slot (90 percent by default),
so a pull request that eats the last of the headroom is caught while there is
still room to fix it. It prints the numbers either way so CI logs show the
trend.

Usage: check_app_size.py BUILD_DIR [--max-percent N]
Run it inside an ESP-IDF environment (it needs IDF_PATH for the partition
table parser).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path


def smallest_app_slot(table_bin: Path) -> int:
    sys.path.insert(0, os.path.join(os.environ["IDF_PATH"], "components", "partition_table"))
    import gen_esp32part  # type: ignore[import-not-found]

    table = gen_esp32part.PartitionTable.from_binary(table_bin.read_bytes())
    sizes = [p.size for p in table if p.type == gen_esp32part.APP_TYPE]
    if not sizes:
        raise SystemExit(f"no app partition in {table_bin}")
    return min(sizes)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("build_dir", type=Path)
    parser.add_argument("--max-percent", type=float, default=90.0)
    args = parser.parse_args()

    flasher = json.loads((args.build_dir / "flasher_args.json").read_text())
    app = args.build_dir / flasher["app"]["file"]
    table = args.build_dir / flasher["partition-table"]["file"]
    app_size = app.stat().st_size
    slot = smallest_app_slot(table)
    percent = 100.0 * app_size / slot
    print(f"app {app.name}: {app_size} bytes, slot {slot} bytes, {percent:.1f}% used, limit {args.max_percent:.0f}%")
    if percent > args.max_percent:
        print(f"FAIL: app image uses more than {args.max_percent:.0f}% of its slot", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
