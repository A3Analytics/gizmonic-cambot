# cambot companion

`cambot` is the app people use to find, set up and watch Gizmonic Cambot
cameras. It runs on a laptop on the same network as the camera, serves its UI
on `http://127.0.0.1:8766/` and talks to each camera's REST API. The camera
records, indexes and masks faces without it.

It replaces the LAN registrar in `fixr/registrar/` for the first public release
(see `docs/src/mvp-requirements.md`, draft 2). It is in progress.

## Run it

From this repo:

```bash
pip install -e companion
cambot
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

Saved cameras are in `cameras.json` and their tokens in `tokens.json`
(readable only by you) under:

| OS | Folder |
|---|---|
| macOS | `~/Library/Application Support/cambot` |
| Linux | `$XDG_CONFIG_HOME/cambot` or `~/.config/cambot` |
| Windows | `%APPDATA%\cambot` |

Set `CAMBOT_HOME` to use another folder.

## What works so far

- Add a camera by address and password, forget it, see which cameras answer.
- mDNS discovery when `zeroconf` is installed and the camera advertises.
- Live view: the masked frame every 2 s, the masking badge, frame age, a
  stale state when the camera stops answering, an aim grid. Polling pauses
  while the tab is hidden.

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
.venv/bin/python -m pytest test/companion
```
