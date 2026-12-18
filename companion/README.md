# cambot companion

`cambot` is the app people use to find, set up and watch Gizmonic Cambot
cameras. It runs on a laptop on the same network as the camera, serves its UI
on `http://127.0.0.1:8766/` and talks to each camera's REST API. The camera
records, indexes and masks faces without it.

**Cambot is not a safety or security device.** Don't rely on it to protect people
or property, or to raise an alarm.

It replaces the LAN registrar in `fixr/registrar/` for the first public release
(see `docs/src/mvp-requirements.md`). It is in progress.

## Run it

With Python 3.10 or newer and [pipx](https://pipx.pypa.io/stable/installation/):

```bash
pipx install cambot
cambot
```

Or run it without installing: `uvx cambot`. To update it later, run
`pipx upgrade cambot`.

### On Windows, without Python

Download `cambot.exe` from the
[latest release](https://github.com/A3Analytics/gizmonic-cambot/releases/latest)
and double-click it. It needs no Python and no installer.

1. The file is not signed yet, so Windows shows **Windows protected your PC**.
   Choose **More info**, then **Run anyway**. Windows asks only the first time.
2. A black window opens and the companion opens in your browser. Keep the
   window open while you use it. Close it to stop the companion.
3. If Windows Firewall asks about `cambot.exe`, allow **Private networks**.
   That lets it find cameras by mDNS. If you cancel, or the Wi-Fi is set to
   **Public**, add cameras by IP address instead.

To update, download the new `cambot.exe` and replace the old one. Your cameras
and settings stay in `%APPDATA%\cambot`.

Plug the camera's **TTL** port in. If Chrome or Edge lists no serial port,
install the WCH CH340 driver (Windows Update usually adds it by itself), then
replug.

Or, with no download page: install [uv](https://docs.astral.sh/uv/) in
PowerShell, open a new PowerShell window, and run `uvx cambot`. uv downloads
its own Python.

```powershell
powershell -ExecutionPolicy ByPass -c "irm https://astral.sh/uv/install.ps1 | iex"
uvx cambot
```

The `Windows cambot.exe` workflow builds the .exe and runs it on Windows in CI.
`companion/windows/test-windows.ps1` checks what CI cannot, on a real PC.

To work on it, install it from this repo in its own virtual environment:

```bash
python3 -m venv companion/.venv
companion/.venv/bin/pip install -e companion
companion/.venv/bin/cambot
```

or without installing:

```bash
PYTHONPATH=companion/src python3 -m cambot
```

Installing it also installs `zeroconf`, which finds cameras by mDNS. Cameras
advertise `_cambot._tcp` (requirement S-9). Without it, or when mDNS is blocked
on the network, add cameras by IP address.

`cambot --port N` picks another port; `--no-browser` does not open a window.

For a camera that is not found, a forgotten password or a clock that is not set,
see section 9 of [`fixr/SETUP.md`](https://github.com/A3Analytics/gizmonic-cambot/blob/main/fixr/SETUP.md).

## Where things are kept

Saved cameras are in `cameras.json`, their API tokens in `tokens.json`
(readable only by you), and the index history in `history.sqlite`, under:

| OS | Folder |
|---|---|
| macOS | `~/Library/Application Support/cambot` |
| Linux | `$XDG_CONFIG_HOME/cambot` or `~/.config/cambot` |
| Windows | `%APPDATA%\cambot` |

Set `CAMBOT_HOME` to use another folder.

## What works so far

- Add a camera by address and admin password, forget it, see which cameras
  answer. Forgetting does not revoke the token on the camera, which holds at
  most 8; **Connect an AI app** lists them and can remove one. Adding logs in once and saves a token named `cambot on <this
  computer>`; the password is not kept. Adding the same camera again
  revokes the old token. A camera saved by an older companion, with its
  password, is moved to a token the first time it is used (by logging in
  with it). Cameras need firmware with API tokens.
- The setup page (requirements S-3, S-4, S-10, S-11, L-1, L-2), at `/setup/`:
  install firmware and join Wi-Fi from Chrome or Edge with the camera on USB.
  See [The setup page](#the-setup-page).
- First-run setup of a new camera (requirement A-5). After Wi-Fi setup the
  camera has no admin password. The setup page opens this form with the
  address and code filled in; for a camera that already has a password it
  opens **Add a camera**, or the camera itself if it is saved here.
  The search list marks it **New, needs setup** (from its mDNS TXT
  `configured=0`, or `/health` `configured:false` when the TXT record does
  not say), and **Set up a new camera** opens the same form. The user pastes
  the setup link (`http://<ip>/setup#code=…`; the code and the address are
  taken from it) or types the 12-character code, or chooses **I pressed BOOT
  on the camera** (within the last 2 minutes), then chooses the admin
  password twice (10 to 64 characters, no spaces, as the firmware requires).
  The companion calls `POST /api/v1/setup` with a token name and saves the
  token the camera returns, as adding a camera does. The password and the
  code go to the camera only: they are not saved, logged, or put in an error
  message, and the form fields are cleared. Errors say what to do: wrong,
  expired or used code; no recent BOOT press; too many tries (429, with the
  `Retry-After` wait); firmware without setup. A camera that already has a
  password is refused before anything is sent, because setup would replace
  its password and revoke every token; the form offers to add it with its
  password or to reset that password, and adding a new camera by password
  offers setup.
- Resetting a forgotten password. **Forgot the password? Reset it with the
  BOOT button** in the add form sets a new admin password on a camera that is
  already set up. It needs a BOOT press within the last 2 minutes; a setup
  code is not accepted. The camera revokes every token, so every other
  computer and app has to add it again with the new password. This computer
  keeps the new token.
- After setup, an optional step for the camera's name and time zone (the
  laptop's IANA zone by default, chosen from the zones the camera lists at
  `GET /api/v1/timezones`). The companion sends them with
  `POST /api/v1/settings`. Firmware without the settings API answers 404 and
  the step reports that the time zone was not changed. The companion does not
  set the camera's clock yet.
- **Connect an AI app** (requirement C-6), on the **Live** tab. It logs in with
  the camera password, makes a token just for that app and shows it once inside
  settings to copy: a command for Claude Code, JSON for Cursor and Claude
  Desktop, or the plain address and header. Neither the password nor the token
  is saved here. The address is the camera's `.local` name if this computer
  reaches it that way, else its saved address. Claude Desktop reaches local
  servers only through a program it starts, so its settings use the npm package
  `mcp-remote` (MIT, version pinned, not bundled) and need Node.js 18 or newer.
  The same dialog lists every app and computer with a token on the camera, by
  name and date, and can remove any but this computer's own (requirement X-1).
- mDNS discovery when `zeroconf` is installed, as it is by default. It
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
- The live view gives way to other requests. While the camera reads a
  recorded picture or a clip, tests a noul or answers an MCP call, it
  answers live frames with 503 and `X-Cambot-Live: paused` instead of
  searching for faces, and the view shows "Live view paused while the camera
  answers another request (a clip). It resumes on its own." over the last
  frame. The companion answers the same way itself while it holds a camera
  for a recorded picture or clip, so older firmware does not stall either. A
  frame request that takes over 4 s says the camera may be busy. Not yet
  checked on a camera.
- Pause live view / Resume live view button. Paused, the page requests no
  frames, so the camera does no face search, frame copy or Wi-Fi transfer
  for it; recording goes on. The view shows "Live view paused" with a Resume
  button. The choice is kept across reloads.
- **Face masking** switch on the live view (requirement F-7). It shows the
  camera's own setting, and stays off-limits until the camera has given it.
  Turning masking off asks first: faces then show in everything the camera
  sends, for everyone who uses it, pictures for AI models included. The camera
  applies a change at once and keeps it through a restart. Tried on a
  camera.
- Image orientation menu on the live view: rotated 180° (the firmware
  default, because the case holds the board upside down), rotated 90° or 270°
  (for a camera on its side), upright, flipped vertically or mirrored. The camera applies it and keeps it, so face
  masking sees upright faces. A vertical flip alone leaves the picture
  mirror-imaged.

- Index history (requirement A-12). While `cambot` runs, a background thread
  per saved camera copies what the camera recorded and indexed into
  `history.sqlite`: the minutes with frames (`GET /api/v1/recordings`; the
  camera keeps only 12 hours since its last boot in RAM) with each minute's
  peak motion, and every index
  record (keyframe: time, motion, caption, objects, noul scores), walked from
  the card with the MCP tool `read_index_page`. The walk's cursor is saved
  after each page, so a restart resumes where it stopped, and at the end the
  camera parks the cursor after the last line, so later passes copy only new
  records. It runs gently: a pass a minute (on opening the Timeline, at
  once), at most 20 pages of 40 records a pass with a pause between pages,
  and the card is not walked again while indexing and watch questions are
  both off (every 10 minutes at most). A camera that does not answer is
  retried less often, up to every 5 minutes, and its saved history still
  shows. Recordings are copied only while the camera clock is synced.
  Minutes saved without a motion level (from a camera with older firmware, or
  the minute of a restart) get it later from the card
  (`GET /api/v1/recordings/motion`), one hour of video a pass, newest first,
  after the index records; the live view pauses for each. A camera whose firmware
  cannot do that is asked once a pass, so the levels fill in after an update.
  Firmware without `/api/v1/health` or without the MCP tool falls back to
  `/status`, `/indexing`, `/jev` and `GET /api/v1/index/latest`. Forgetting a
  camera deletes its history. The schema keeps the registrar's
  `(camera_id, t)` key, so a record is kept once.
- Timeline page (the Timeline part of requirement A-9), a tab next to Live.
  One day at a time in this computer's time zone, as one horizontal strip:
  the mouse wheel zooms in and out around the pointer (Shift+wheel pans; +, -
  and 0 on the keyboard). Lanes stacked under one time axis show the minutes
  recorded with each minute's peak motion (and the motion at each keyframe),
  one lane per noul plotting its score
  from 0 to 1, and a bar for each keyframe with a caption. Hover to scrub: the
  time, caption, score or motion come from the local copy, without asking the
  camera.
  Click a time for its recorded picture (`/api/v1/frame/<time>`, masked), step
  10 s with the buttons or the arrow keys, and see the keyframes with their
  captions and noul scores. Drag to choose a range (up to 10 minutes), then
  **Play** it in the page or **Download clip** as `.mjpg` (opens in VLC, or
  `ffplay -f mjpeg file.mjpg`). It says when there are no recordings yet,
  when the camera clock is not set, when indexing is off (recorded minutes
  and their motion still show, but no captions or scores), and when the camera
  is not answering.
  - Motion is the average change over the whole picture, so it is small: on one
    OT-2 run, 0.1 to 0.2% with nothing obvious moving, 0.3 to 1.2% for
    pipette movements and 3 to 16% for the gantry crossing the picture. The bars
    are on a logarithmic scale so that all of these show.
  - Minutes whose motion is not known are hatched, with the reason above the
    strip: older firmware, not read from the card yet, or no longer on the card.
  - The note by the clip buttons says whether the camera's face masking is on.
  - **Download clip** saves the pictures the player has loaded, and loads the
    rest first, showing how far it is. The camera is not asked twice. It goes
    on while you look at another time, camera or page; closing or reloading the
    page ends it, after a warning.
  - **Play** loads the range 20 seconds at a time (`static/player.js`,
    `GET /api/cameras/<id>/clip`) and starts as soon as the rest of
    a piece should arrive in time. The bar under the picture shows what is loaded (light) and played
    (dark), the picture carries its time, and the marker on the Timeline moves
    along. If loading falls behind, it says so and waits. A paused or finished
    clip keeps what it has loaded; choosing another time drops it. There is no
    seeking yet.
  - The camera sends the pictures of a clip without their times, so the player
    spreads them evenly over each 20 seconds. The times shown are estimates.
  - Face masking makes clips slow, and the page says so. Measured on a camera
    on 16 Dec 2026, one minute of video took about 50 s to load with masking
    off, 2 min 20 s with it on and nothing moving, and 4 min 50 s with movement
    and a face now and then.
  - The camera answers recorded pictures and clips one by one, so the
    companion sends one at a time per camera and waits up to 30 s for it.
  - The picture shown is the recorded one nearest the time chosen, up to 60 s
    away. If it is 3 s or more off, the page gives the picture's own time. While a
    picture or clip loads the panel says so, and a failure shows only its
    message: `static/picture.js` keeps an `<img>` off the page unless it holds
    a loaded picture, for the live view too.

- **Scene and alerts** page (A-7 and the noul part of A-10), a tab next to
  Timeline (`static/scene.js`).
  - **Watching:** the Watch switch, and **Keep on after a restart**
    (`indexing.keep_on`), which brings captions and watching back at boot. Nothing is
    scored before the camera clock is set. Alert status, read from
    `/api/v1/health` every 10 s: alerts sent and failed, and the last of each
    with its time, noul, HTTP status and the time from picture to reply. The
    alert address is never shown.
  - **Nouls:** list, add, edit, delete, and four starter nouls to copy. **Test**
    scores a noul on the live frame without alerting. Each noul can have an
    alert address (https, a Slack incoming webhook, a Telegram bot, or anything
    that takes `{"text": ...}`) and fire when the answer turns yes or turns no.
    The address is a hidden field and the page never displays it. **Send to
    Telegram** under the field explains the Telegram address: make a bot with
    @BotFather (`/newbot`), send it a message, read the chat id from
    `https://api.telegram.org/bot<TOKEN>/getUpdates`, and use
    `https://api.telegram.org/bot<TOKEN>/sendMessage?chat_id=<CHAT_ID>`. The bot
    token is in that address, so treat it like a Slack webhook.
  - **Example pictures** (`static/examples.js`): up to four yes and no
    pictures per saved noul, from **Save live frame as yes / as no** or
    **Upload picture** (JPEG or PNG, scaled to 640 x 480 and sent as a JPEG
    under 80 KB). Thumbnails show each one's side; switch the side or delete
    one. Unless face masking is off, the camera masks faces before it stores
    a picture. **Test** and Watch score the noul against its examples.
  - **Model keys:** set or clear the JEV, OpenAI and Anthropic keys; the page
    shows only the last four characters. **Test** (JEV only) scores one frame
    and names the problem: network, bad key, no credit, rate limit.
  - Tested on a camera on 18 Dec 2026: about 1.5 s from picture to Slack's
    reply, and alerts still sent after a restart with keep-on. Telegram, same
    day and same firmware: HTTP 200 and the message in the chat, 3.9 s from
    picture to reply.

Next, in the order of the plan: model keys in first-run setup, settings,
health, ask.

## The setup page

`src/cambot/static/setup/` is one static bundle for two places (S-11, and S-12 after the MVP): the
companion serves it at `/setup/`, and the same folder can be published on a
website over HTTPS. It uses only relative paths and loads nothing from other
sites. In the companion it hands the camera over; elsewhere it shows how to
install the companion.

| File | Job |
|---|---|
| `flow.js` | The steps, without the page |
| `flash.js` | Reads the manifest, checks the board, writes and verifies the image |
| `improv.js`, `serial.js` | Wi-Fi setup and the camera's log over USB |
| `problems.js` | Each known failure and its fix |
| `page.js`, `index.html`, `setup.css` | The page |
| `vendor/` | esptool-js, pinned; its README has the license and why not ESP Web Tools |

**Firmware.** The page installs what is in `setup/firmware/`, which is not in
git. Copy `manifest.json`, the images it names, `SHA256SUMS`, `LICENSE.txt` and
`THIRD_PARTY_NOTICES.txt` there from a release, or from `firmware/tools/package_release.py`. Without them the
page still sets up Wi-Fi.

**Settings.** Before writing, the page checks the board. If it finds saved
settings it asks whether to keep or erase them. It offers to keep them only
when the board's partition table is the same as the image's. It never takes the
settings partition from an image (a merged image has padding there): it skips
that partition to keep settings and blanks it to erase them.

To see the page without a camera, with a pretend board in each state:

```bash
python test/companion/setup_preview.py
```

## Design rules

- The UI in `src/cambot/static/` is plain HTML, CSS and JS with no build step.
  It calls the camera only as `${cameraBase(id)}/api/v1/...`, so the camera can
  serve the same files later (requirement A-14).
- The server listens on 127.0.0.1 only. It refuses other `Host` values and
  other origins, and API routes need the `X-Cambot-Client: 1` header.
- The proxy forwards only `/api/v1/*` and `/mcp`, and passes back only the
  headers the UI needs. Tokens never appear in responses, logs or errors.
- Passwords and setup codes pass through the companion to the camera once.
  They are never saved, logged or echoed back.

## Tests

```bash
companion/.venv/bin/pip install pytest
companion/.venv/bin/python -m pytest test/companion
```

`test/companion/test_companion.py` runs the server against a fake camera on
127.0.0.1. Set `FakeCamera.configured = False` (the `new_camera` fixture)
for a camera that still needs setup.

`test/companion/test_static_js.py` runs the picture panel on a fake page with
node (skipped without it).

`test/companion/test_setup_page.py` runs the setup page against a pretend board
(`fake_board.js`: boot ROM, flash and Improv) with node, and checks that the
companion serves it.

`test/companion/test_history.py` covers the history sync and the Timeline
routes against `test/companion/fake_history_camera.py`, a fake camera with
recorded minutes, index files paged like the firmware, recorded frames and
clips. Run that fake on its own to try the UI. It saves no camera for you:
in a scratch `CAMBOT_HOME`, add `cambot-f00d` at `127.0.0.1:8901` to
`cameras.json` and its test token (`TOKEN` in that file) to `tokens.json`.

```bash
python test/companion/fake_history_camera.py --port 8901   # a busy morning
python test/companion/fake_history_camera.py --port 8901 --no-clock --indexing-off --empty
```

## Package

The version is `__version__` in `src/cambot/__init__.py`, and nowhere else.
Every file under `src/cambot/static/` is packaged. To build the package and
check it the way CI does:

```bash
python -m pip install build
python -m build companion
python test/companion/smoke_installed.py --dist companion/dist
```

To publish it, follow
[`docs/src/release-checklist.md`](https://github.com/A3Analytics/gizmonic-cambot/blob/main/docs/src/release-checklist.md).

## License and use

`cambot` is licensed under
[Apache-2.0](https://github.com/A3Analytics/gizmonic-cambot/blob/main/licenses/Apache-2.0.txt).
We also ask that you follow our
[use policy](https://github.com/A3Analytics/gizmonic-cambot/blob/main/USE_POLICY.md):
equipment, not people. It is a request, not a license term.
