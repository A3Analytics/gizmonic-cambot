# FIXR

Setup lives here. [`SETUP.md`](SETUP.md) is the shared guide for a person or a
coding agent.

An agent reads `SETUP.md` first, then the closest host profile for the computer
it is on. Profiles are JSON + notes under `profiles/`. The shipped example is
[`profiles/macos-arm64.json`](profiles/macos-arm64.json) with notes in
[`profiles/macos-arm64.md`](profiles/macos-arm64.md).

If the guide fails on another computer, or you have useful tips for a different
architecture, add two files and open a pull request:

- `profiles/<id>.json`, matching [`schema/host-profile.schema.json`](schema/host-profile.schema.json)
- `profiles/<id>.md`, the setup notes for that system

Leave every secret value out of both files.

## What a profile may contain

Operating system, CPU, the Python interpreter to use, tool versions, the LAN
address observed that day, and optional Wi-Fi notes. Passwords and API keys
appear only as the environment variable names in `secrets`.

| Value | Where it lives |
|---|---|
| Wi-Fi password | `CAMBOT_WIFI_PASSWORD` |
| Camera API token, for the registrar | `CAMBOT_CAMERA_PASSWORD` (the old name; see below) |
| Model API key | `CAMBOT_MODEL_KEY` |
| Host time zone, for the registrar | `CAMBOT_TZ` or `TZ` (IANA), or `setup.time_zone` in the profile |

`ask_before_setup` is the list an agent still has to get from the user. Do not
guess a time zone, a scene description, or a model endpoint.

## Registrar

You do not need the registrar to set up or watch a camera: use the companion app
in [`companion/`](../companion/README.md). The registrar is a development tool
that the companion is replacing, and it is not part of the first public release
(see `docs/src/mvp-requirements.md`, still a draft). It is still the only page
for:

- editing watch questions ("nouls") and their example images
- switching captions (GPT), watch questions (JEV) and face masking on or off
- asking questions about what the camera saw

The camera's API does the first two as well (`SETUP.md`, S7 and S8).

`registrar/serve.py` is a small web app on this computer. It lists only cameras
that register themselves, and only a firmware built with `CAMBOT_REGISTRAR_URL`
in `secrets.h` does that: it POSTs its identity to `/api/register` every 15
seconds. The page reloads `GET /api/v1/frame.jpg` from the camera every two
seconds by default. The **High performance** switch on the page drops that to
0.5 s and leaves capture at 5 fps; leave it off during install. The registrar
uses the TCP source address as the camera's IP, so the message cannot point the
viewer at some other host. Starting the registrar turns GPT and JEV indexing off
on every camera it lists.

To build for the registrar, copy `firmware/main/secrets.h.example` to
`secrets.h` and fill every required field. The camera copies those values into
NVS on first boot and again whenever the file changes, replacing the settings
and admin password it had.

The registration message is specified in
[`schema/camera-registration.schema.json`](schema/camera-registration.schema.json).

The registrar sends `CAMBOT_CAMERA_PASSWORD` to the camera as
`Authorization: Bearer`. The camera accepts only API tokens there, so put a
**token** (`cbt_...`) in that variable, not the camera password; with the
password every request fails with 401. `SETUP.md` S7 shows how to make one. There
is one value for all cameras, so the registrar works with one camera at a time.

```bash
export CAMBOT_CAMERA_PASSWORD    # hidden prompt or your own shell; do not echo it
export CAMBOT_TZ=America/Los_Angeles
python3 fixr/registrar/serve.py
```

The process prints the LAN address and `tz=...` it resolved. Use the Python
interpreter from your host profile when the system `python3` is too old.

```bash
python3 fixr/registrar/serve.py --check
```

`--check` validates a host profile. By default it uses the first
`profiles/*.json` file; set `CAMBOT_HOST_PROFILE` to a path or profile id to
pick another.

To check that JEV scores keep reaching the page, run the watch script with
the registrar up. It turns JEV on, polls the way the page does, prints every
new score and the longest gap, then turns JEV and GPT indexing off.

```bash
.venv/bin/python test/hil/jev_watch.py --seconds 60 --poll 0.5 \
  --registrar http://127.0.0.1:8765 --serial /dev/cu.usbserial-XXXX
```

Runtime state is written under `fixr/run/`, which is gitignored. If
`fixr/run/secrets.env` exists, the registrar loads it at startup and does not
override variables already set in the environment. The token can go in that file
as `CAMBOT_CAMERA_PASSWORD=...`. Do not commit it, and do not paste the value
into chat.
