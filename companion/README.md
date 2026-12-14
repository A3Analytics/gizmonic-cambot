# cambot companion

`cambot` is the app people use to find, set up and watch Gizmonic Cambot
cameras. It runs on a laptop on the same network as the camera, serves its UI
on `http://127.0.0.1:8766/` and talks to each camera's REST API. The camera
records, indexes and masks faces without it.

It replaces the LAN registrar in `fixr/registrar/` for the first public release
(see `docs/src/mvp-requirements.md`, draft 2). It is in progress.

## Run it

From this repo, in its own virtual environment:

```bash
python3 -m venv companion/.venv
companion/.venv/bin/pip install -e 'companion[discovery]'
companion/.venv/bin/cambot
```

or without installing:

```bash
PYTHONPATH=companion/src python3 -m cambot
```

Add `[discovery]` (`pip install -e 'companion[discovery]'`) to find cameras by
mDNS. Cameras advertise `_cambot._tcp` (requirement S-9). Without the extra,
or when mDNS is blocked on the network, add cameras by IP address.

`cambot --port N` picks another port; `--no-browser` does not open a window.

## Where things are kept

Saved cameras are in `cameras.json` and their API tokens in `tokens.json`
(readable only by you) under:

| OS | Folder |
|---|---|
| macOS | `~/Library/Application Support/cambot` |
| Linux | `$XDG_CONFIG_HOME/cambot` or `~/.config/cambot` |
| Windows | `%APPDATA%\cambot` |

Set `CAMBOT_HOME` to use another folder.

## What works so far

- Add a camera by address and admin password, forget it, see which cameras
  answer. Adding logs in once and saves a token named `cambot on <this
  computer>`; the password is not kept. Adding the same camera again
  revokes the old token. A camera saved by an older companion, with its
  password, is moved to a token the first time it is used (by logging in
  with it). Cameras need firmware with API tokens.
- mDNS discovery when `zeroconf` is installed (the `[discovery]` extra). It
  lists IPv4 addresses first and never offers an IPv6 link-local address.
- A camera keeps working when the router gives it a new IP address. Cameras
  are saved by address and by mDNS name (`cambot-xxxx.local`). When a camera
  saved by address stops answering, the companion looks it up by name in the
  background (zeroconf if installed, else the system's `.local` resolver),
  checks that the same camera id answers there, and updates `cameras.json`.
  It looks each camera up at most every 30 s, and the list shows it online
  again on its next refresh. A camera added by name is not looked up again.
- Live view: a masked frame about every 2 s, the masking badge, "Updated N s
  ago", a stale state when the camera stops answering, an aim grid. Polling
  pauses while the tab is hidden. Checked against a camera on 13 Dec 2026:
  found by mDNS, faces masked in live view.
- Image orientation menu on the live view: rotated 180° (the firmware
  default, because the case holds the board upside down), upright, flipped
  vertically or mirrored. The camera applies it and keeps it, so face
  masking sees upright faces. A vertical flip alone leaves the picture
  mirror-imaged.

Next, in the order of the plan: first-run setup with the setup code, Scene
page and nouls, settings, health, index history, timeline, ask.

## Design rules

- The UI in `src/cambot/static/` is plain HTML, CSS and JS with no build step.
  It calls the camera only as `${cameraBase(id)}/api/v1/...`, so the camera can
  serve the same files later (requirement A-14).
- The server listens on 127.0.0.1 only. It refuses other `Host` values and
  other origins, and API routes need the `X-Cambot-Client: 1` header.
- The proxy forwards only `/api/v1/*` and `/mcp`, and passes back only the
  headers the UI needs. Tokens never appear in responses, logs or errors.

## Tests

```bash
companion/.venv/bin/pip install pytest
companion/.venv/bin/python -m pytest test/companion
```
