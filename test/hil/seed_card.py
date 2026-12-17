#!/usr/bin/env python3
"""Fill an SD card with generated footage, so smoke.py tests a full card.

    python test/hil/seed_card.py /media/me/CARD --manifest seed.json

Some faults only show once a card holds hundreds of files: with about 850
index files, main at 04fbddf ran out of internal RAM on every lookup. This
writes one file pair a minute, 16 hours (960 pairs) by default, in the layout
the recorder uses. Each picture carries its own time in a JPEG comment, which
survives face masking when there is no face, so smoke.py can tell a right
picture from a wrong one.

It only adds files. It never formats, deletes or overwrites, and stops if the
card already has footage in those hours. Needs Pillow.
"""

from __future__ import annotations

import argparse
import io
import json
import shutil
import struct
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path

IDX = struct.Struct("<QIIH")  # t_ms, offset, length, motion (firmware: cambot_idx.h)
TAG = b"cambot-seed "


def iso(when: datetime) -> str:
    return when.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def picture(when: datetime) -> bytes:
    """A 640x480 JPEG with the time drawn on it and in its comment."""
    from PIL import Image, ImageDraw

    image = Image.new("RGB", (640, 480), (30, 60 + when.minute, 90 + when.hour * 4))
    draw = ImageDraw.Draw(image)
    draw.rectangle((0, 430, 640, 480), fill=(0, 0, 0))
    draw.text((16, 448), f"generated test picture {iso(when)}", fill=(255, 255, 255))
    out = io.BytesIO()
    image.save(out, "JPEG", quality=70)
    jpeg = out.getvalue()
    comment = TAG + iso(when).encode()
    return jpeg[:2] + b"\xff\xfe" + struct.pack(">H", len(comment) + 2) + comment + jpeg[2:]


def seed(card: Path, end: datetime, hours: int, step_s: int) -> dict:
    end = end.astimezone(timezone.utc).replace(minute=0, second=0, microsecond=0)
    first = end - timedelta(hours=hours)
    rec = card / "cambot" / "rec"
    folders = [rec / (first + timedelta(hours=h)).strftime("%Y-%m-%d/%H") for h in range(hours)]
    taken = [str(folder) for folder in folders if folder.exists()]
    if taken:
        raise SystemExit(f"The card already has footage in {taken[0]}. Nothing was written; choose another --end.")
    need = hours * 3600 // step_s * 20_000
    if shutil.disk_usage(card).free < need * 2:
        raise SystemExit("Not enough free space on the card. Nothing was written.")
    for folder in folders:
        folder.mkdir(parents=True)
    for m in range(hours * 60):
        minute = first + timedelta(minutes=m)
        base = rec / minute.strftime("%Y-%m-%d/%H/%Y-%m-%dT%H-%M-%SZ")
        blob, index = bytearray(), bytearray()
        for second in range(0, 60, step_s):
            when = minute + timedelta(seconds=second)
            jpeg = picture(when)
            index += IDX.pack(int(when.timestamp()) * 1000, len(blob), len(jpeg), 0)
            blob += jpeg
        Path(f"{base}.mjpg").write_bytes(blob)
        Path(f"{base}.idx").write_bytes(index)
    return {"first": iso(first), "end": iso(end), "step_s": step_s, "index_files": hours * 60}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("card", type=Path, help="where the card is mounted")
    parser.add_argument("--manifest", type=Path, required=True, help="file to write for smoke.py --seeded")
    parser.add_argument("--hours", type=int, default=16, help="hours of footage, 60 file pairs each (default 16)")
    parser.add_argument("--step", type=int, default=15, choices=(5, 10, 15, 20, 30), help="seconds between pictures")
    parser.add_argument("--end", help="ISO time the footage ends, on the hour (default: 24 hours ago)")
    args = parser.parse_args(argv)
    if not args.card.is_dir() or args.card.resolve() == Path("/"):
        sys.exit(f"{args.card} is not a mounted card.")
    if args.hours < 1:
        sys.exit("--hours must be at least 1.")
    now = datetime.now(timezone.utc)
    end = datetime.fromisoformat(args.end.replace("Z", "+00:00")) if args.end else now - timedelta(days=1)
    if end.tzinfo is None:
        sys.exit("--end needs a zone, for example 2026-12-14T00:00:00Z.")
    if end > now:
        sys.exit("--end must be in the past.")
    manifest = seed(args.card, end, args.hours, args.step)
    args.manifest.write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Wrote {manifest['index_files']} file pairs, {manifest['first']} to {manifest['end']}. Eject the card before removing it.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
