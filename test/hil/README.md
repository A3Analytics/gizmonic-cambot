# Checks on a real camera

Run by hand; CI has no camera.

## Smoke test

`smoke.py` checks that a camera can record, list, show a recorded picture and
play a clip, and that it keeps recording meanwhile. It takes about three
minutes, changes nothing on the camera, and needs only Python 3.10. Run it on
the exact build that a firmware or Timeline pull request would merge, and paste
its summary into the pull request.

```bash
CAMBOT_TOKEN=... python test/hil/smoke.py --host <camera address> --commit <commit>
```

`--token-file <file>` reads the token from a file instead. The token is never
printed.

| Exit status | Meaning |
|---|---|
| 0 | Passed |
| 1 | A check failed |
| 2 | Could not run in full: no card or token, a nearly empty card, another build. Not a pass. |

Each picture must be from the time asked for. An answer of 200 is not enough:
firmware 04fbddf answered 200 with pictures from days earlier.

## A full card

That fault came from the number of files on the card, so the test needs at
least 15 hours of video on it, about 900 files. A camera that has recorded that
long has them: the test then fetches its own pictures from 1 to 14 hours back
and checks their times.

For a camera with less video, `seed_card.py` adds 16 hours of generated footage
(960 file pairs) and writes a manifest for `--seeded`. This needs the card in a
computer:

```bash
pip install pillow
python test/hil/seed_card.py <where the card is mounted> --manifest seed.json
```

It only adds files. The camera deletes its oldest hours when the card is nearly
full, so fill the card again when the old pictures start to answer 404.

## Other checks

`record_check.py`, `perf_check.py` and `jev_watch.py` are narrower and older.
They send `CAMBOT_CAMERA_PASSWORD` as the token, so set it to an API token. They
exit 0 when it is not set, which is not a pass.
