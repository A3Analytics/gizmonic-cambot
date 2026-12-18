---
title: "Gizmonic Cambot: setup and installation guide"
subtitle: "For people and for coding agents (Cursor, Claude Code, Codex, ...)"
author: "Gizmonic Cambot project · CC BY 4.0"
date: "Guide rev B · firmware and companion on main · December 2026"
---

<div class="note">
<strong>Status.</strong> Steps S1 to S10 use only what is in this repository today. You
flash a released firmware (S4, option A) or build it from source (option B), join
Wi-Fi with a script over USB, and finish setup in the companion app. Today <code>cambot</code> only starts the
companion app: subcommands such as <code>cambot flash</code> or
<code>cambot provision</code> are planned and not built (Appendix B). Do not
invent <code>cambot</code> commands.
</div>

## Proven on

This guide was first carried out on the host documented in
[profiles/macos-arm64.json](profiles/macos-arm64.json). Notes from that run
are [profiles/macos-arm64.md](profiles/macos-arm64.md). Treat that pair as a
worked example for Apple Silicon macOS, not as your machine. That run used a
`secrets.h` and the registrar. The separate parts of the path below have been
used on a camera, but nobody has yet walked an erased board through all of it in
one go.

An agent reads this file first, then the closest profile for the computer it
is on. If these steps fail on another system, or you learn something useful for
Linux, Windows, or another macOS layout, add `profiles/<id>.json` matching
[schema/host-profile.schema.json](schema/host-profile.schema.json) and
`profiles/<id>.md` describing what that computer needed, leave every secret
value out of both files, and open a pull request so other agents can reuse the
tips.

## 0. Agent contract (read first)

This section is for coding agents. People can skip to section 1.

**Goal:** a Gizmonic Cambot is recording to its SD card, reachable on the
user's LAN at `http://cambot-XXXX.local/`, saved in the companion app, and
registered as an MCP server in the user's editor.

**Ask the user for these before starting. Never guess them:**

| Input | Notes |
|---|---|
| Wi-Fi SSID | Must be a **2.4 GHz** network, WPA2 or WPA3 Personal |
| Wi-Fi password | Have the user type it into a hidden prompt, or set `CAMBOT_WIFI_PASSWORD` themselves |
| Model endpoint | Base URL, model name, API key. Optional; recording works without it. Today's firmware can only caption with OpenAI (S7), so say so if the user names another endpoint. |
| Time zone | IANA name such as `America/Los_Angeles`; chosen in the companion in S5 |
| What the camera watches | One or two sentences, for the scene description |

The user also chooses the camera's admin password, in S5. They type it into the
companion themselves; do not ask for it in chat.

**Rules:**

1. **Never print, log, echo or commit** the Wi-Fi password, the model API key,
   the camera password or a camera token. Pass them through environment
   variables, stdin (`-`) or a hidden prompt. If a secret appears in output,
   tell the user. The one-time setup link from S5 lets whoever opens it first
   choose the camera's password: give it to the user and write it nowhere else.
2. **Ask before any destructive step.** That means formatting an SD card,
   erasing flash, or rotating a token. Resetting the camera's password with the
   BOOT button counts, because it revokes every token. These steps are marked ⚠
   below.
3. **Physical steps belong to the user.** Plugging cables, pressing BOOT/RST
   and inserting the card. Say exactly what to do and wait for confirmation.
4. **Verify every step** with its *Expect* check before moving on. If a check
   fails, use that step's *If it fails* table, then section 9. Stop after two
   failed attempts at the same step and report what you saw.
5. Use the commands in this guide. Do not use the planned ones in Appendix B.

**Step outline:** S1 tools → S2 SD card → S3 connect → S4 flash → S5 Wi-Fi and
password → S6 verify → S7 model → S8 scene → S9 mount and aim → S10 editor
(MCP).

## 1. What you need

| Item | Notes |
|---|---|
| FORIOT ESP32-S3-CAM (OV3660, N16R8) | The only board the firmware supports today |
| microSD card, 8–128 GB, FAT32 | High-endurance recommended. 32 GB holds about 4 days at default settings. |
| USB-C **data** cable | Charge-only cables are the most common setup failure |
| Computer | macOS 12+, Linux, or Windows 10+, with Python 3.10+. Only macOS has been tried. |
| 2.4 GHz Wi-Fi | Most dual-band routers broadcast it, sometimes under a separate name |
| Printed case and a foot | Optional for setup; needed for mounting |

## S1. Install the tools

You need the companion app and a way to flash the firmware. To flash a release,
the small `esptool` program is enough (S4, option A): skip ESP-IDF. You need
ESP-IDF 5.5 only to build the firmware from source.

**ESP-IDF** (only for option B)**:** install v5.5.x for the `esp32s3` target with
[Espressif's guide](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32s3/get-started/index.html).
This guide assumes it is in `~/esp/esp-idf`. Then, in each new terminal:

```bash
. "$HOME/esp/esp-idf/export.sh"
```

**Companion**, with Python 3.10 or newer and
[pipx](https://pipx.pypa.io/stable/installation/):

```bash
pipx install cambot
cambot --version
```

With `uv` instead of pipx, use `uvx cambot` wherever this guide says `cambot`.

On Windows without Python, download `cambot.exe` from the latest release and
use `.\cambot.exe` wherever this guide says `cambot`
([details](../companion/README.md#on-windows-without-python)).

**Expect:** `cambot --version` prints a version. For option B,
`idf.py --version` prints v5.5.

| If it fails | Fix |
|---|---|
| `cambot` not found after installing | Run `pipx ensurepath`, then open a new terminal |
| Python is older than 3.10 (common on macOS) | Give pipx a newer one by its full path, for example `pipx install --python /opt/homebrew/bin/python3.13 cambot`. Use the same one in place of `python3` in S4 |
| `cmake` or `ninja` not found | macOS `brew install cmake ninja`; Debian/Ubuntu `sudo apt install cmake ninja-build` |
| No serial port later on Windows or older macOS | Install the WCH CH340/CH341 driver, then replug the board |

## S2. Insert the SD card ⚠ (format if needed)

The card must be formatted as **FAT32**. The camera does not format cards. It
reports `sd=none` for a missing card, an unformatted one and an exFAT one alike.
Cards of 64 GB and up are usually sold as exFAT.

⚠ Formatting erases the card. Ask the user first, and have them pick the right
disk. On Windows the built-in tool stops at 32 GB for FAT32, so a larger card
needs another formatter.

**User does:** insert the microSD card into the slot on the **back** of the
board, contacts facing the board, until it clicks. Do this with the board
unplugged.

## S3. Connect the TTL port

The board has two USB-C ports on its bottom edge. **Use the one labeled TTL**
(a CH340 USB-serial chip). It flashes reliably and carries the logs. The other
port (OTG) is the ESP32's native USB. It works, but it resets the chip every
time a program opens it.

**User does:** plug a data cable into the **TTL** port.

**Run** (macOS, then Linux; on Windows look in Device Manager under Ports):

```bash
ls /dev/cu.usbserial*
ls /dev/ttyUSB*
```

**Expect:** exactly one device, such as `/dev/cu.usbserial-XXXX` (macOS),
`/dev/ttyUSB0` (Linux) or `COM5` (Windows). Use it as `PORT` below.

| If it fails | Fix |
|---|---|
| No ports at all | Try another cable (charge-only cables are common), then another USB port. Avoid unpowered hubs. |
| Only `/dev/cu.usbmodem*` or `/dev/ttyACM*` (VID `303a`) | The cable is in the OTG port. Move it to TTL (VID `1a86`). |
| Linux `permission denied` | `sudo usermod -aG dialout $USER`, then log out and back in |

## S4. Flash the firmware ⚠

Flashing replaces the firmware on the board. Confirm with the user first if the
board was in use. Whether its Wi-Fi, password and settings survive depends on
the option below.

### Option A. Flash a released build

This option needs no ESP-IDF. The files are in the
[latest release](https://github.com/A3Analytics/gizmonic-cambot/releases/latest).
Both commands below were tried with v0.1.0 on a camera, from a Linux computer.

**Run:**

```bash
mkdir -p ~/cambot-release
python3 -m venv ~/cambot-release/.venv
~/cambot-release/.venv/bin/pip install esptool
curl -fL --output-dir ~/cambot-release \
  -O https://github.com/A3Analytics/gizmonic-cambot/releases/latest/download/cambot-esp32s3-merged.bin \
  -O https://github.com/A3Analytics/gizmonic-cambot/releases/latest/download/SHA256SUMS
(cd ~/cambot-release && shasum -a 256 -c --ignore-missing SHA256SUMS)
```

On Linux use `sha256sum` in place of `shasum -a 256`. **Expect**
`cambot-esp32s3-merged.bin: OK`. If it says anything else, delete both files and
download them again. Do not flash the file.

⚠ **The merged file erases the camera's settings:** Wi-Fi, password, API tokens
and everything else saved on the board. Recordings on the SD card stay. Use it
for a new board, or one you want to set up again, and ask the user first:

```bash
~/cambot-release/.venv/bin/python -m esptool --chip esp32s3 --port PORT --baud 115200 \
  write_flash 0x0 ~/cambot-release/cambot-esp32s3-merged.bin
```

**To update a camera and keep its settings**, download every file of the release
into that folder, check them the same way, and flash the separate images, which
skip the settings area:

```bash
(cd ~/cambot-release && .venv/bin/python -m esptool \
  --chip esp32s3 --port PORT --baud 115200 write_flash @flash_args)
```

Then open the log, **user does:** tap **RST**, and look for the boot lines under
*Expect* below. An `App version:` line just before them gives the release:

```bash
~/cambot-release/.venv/bin/python -m serial.tools.miniterm PORT 115200
```

### Option B. Build from source

Flashing this way keeps the settings of a Cambot that was already set up.

Build without `firmware/main/secrets.h`. That file is only for development with
the registrar (see [README.md](README.md)).

**Run**, in the terminal where you loaded ESP-IDF:

```bash
cd firmware
idf.py build
idf.py -p PORT -b 115200 flash monitor
```

Use **115200 baud**. This board's CH340 link drops at higher speeds. The first
build takes several minutes.

### Check the boot

**Expect** in the log, then leave the monitor with Ctrl+]:

```text
boot=HELLO cambot fw=setup board=foriot_s3cam id=cambot-XXXX
chip=esp32s3 cores=2 rev=... flash_mb=16 psram_mb=8
camera=ok pid=0x3660 bytes=... width=640 height=480
sd=ok size_gb=...
wifi=unset (no SSID saved; waiting for setup)
```

`cambot-XXXX` is the camera's id. Write it down; the steps below use
`cambot-ab12`.

| If it fails | Fix |
|---|---|
| `Failed to connect to ESP32-S3` / `No serial data received` | **User does:** hold **BOOT**, tap **RST**, release **BOOT**. Then rerun. |
| Fails partway through | Rerun once. Check the speed is still 115200 and the cable is not loose. |
| `psram_mb=0` | Not an N16R8 board, or a changed `sdkconfig`. Use the repository's `sdkconfig.defaults`. |
| `camera=fail` | Unplug. Reseat the camera flex cable (contacts toward the board) and the module. |
| `sd=none` | Unplug and reseat the card. If it stays, the card is not FAT32 (S2). |
| `wifi=connecting` instead of `wifi=unset` | The board was set up before. Skip to the last part of S5, or run the Wi-Fi script again to change network. |
| Boots an old version, or not at all, on a board with very old Cambot firmware | ⚠ The partition layout changed. With the user's OK, `idf.py -p PORT erase-flash` (option A: `python -m esptool --port PORT erase_flash`) and flash again. This erases all its settings. |

## S5. Join Wi-Fi and choose the password

**Wi-Fi.** Run this from the repository root, in a terminal where ESP-IDF is
loaded (it has the `pyserial` package the script needs). If you flashed a
release, use `~/cambot-release/.venv/bin/python` instead of `python`; `esptool`
brought `pyserial` with it. Close the serial
monitor first. The Wi-Fi password never appears on the command line:

```bash
python firmware/tools/improv_wifi.py --port PORT --ssid "<SSID from user>"
# prompts for the password, or reads CAMBOT_WIFI_PASSWORD if it is set
```

Without `--ssid` it lists the networks the camera can see and asks which one.

**Expect:** `Joined. The camera saved the network.` and a one-time link,
`http://<ip>/setup#code=...`. The link works once, for 30 minutes, and five
wrong codes cancel it. `improv_wifi.py --info` shows the camera's state and
prints a fresh link, which replaces the last one.

**Password.** Start the companion:

```bash
cambot
```

It opens `http://127.0.0.1:8766/`. **User does:**

1. Choose **Set up a new camera** and paste the link. The camera may also be
   listed as **New, needs setup**; then only the 12-character code is needed.
   Instead of the code, the user can press and release **BOOT** on the running
   camera and choose **I pressed BOOT on the camera** within 2 minutes.
2. Choose the camera's admin password: 10 to 64 characters, no spaces. Keep it
   in a password manager. The companion does not save it; it keeps a token made
   for this computer.
3. Enter a name and the time zone.

**Expect:** the camera appears in the companion with a live picture.

*Without the companion:* open the link in a browser on the same network and
choose the password there. Add the camera to the companion later with **Add
camera**, its address and that password.

*A camera that already has a password:* use **Add camera** with its address and
password. If nobody knows the password, see section 9.

| If it fails | Meaning | Fix |
|---|---|---|
| `Failed: ... could not join that network` | The camera kept its old settings. The serial log says why: `wifi=disconnected reason=N` | See the next three rows |
| `reason=201` | Network not found | Wrong SSID, or a 5 GHz-only network. Ask the user for the 2.4 GHz name. |
| `reason=202`, `15` or `204` | Authentication or handshake failed | Wrong password. Ask the user to re-enter it. One such line before `wifi=ip=` is harmless. |
| `reason=203` | Association refused | MAC filtering or a full access point; the user checks the router |
| `The camera did not answer` | Port busy, or the camera is still starting | Close the serial monitor, wait 10 seconds, try again |
| The companion cannot reach the camera | Different network, or a guest network that separates its devices | See *Camera not found* in section 9 |
| Code wrong, expired or used | | Make a fresh link with `--info`, or use BOOT |

Guest networks with a sign-in page are not supported.

## S6. Verify the camera

**Run:**

```bash
curl -s http://cambot-ab12.local/health
```

No password is needed. Opening `http://cambot-ab12.local/` in a browser shows
the same facts. If the name does not resolve, use the IP address from S5.

**Expect:** `"status":"ok"` and an empty `problems` list, a minute or two after
the camera joins Wi-Fi. In the companion, the **Live** tab shows a sharp,
correctly colored, upright picture. **Agents:** look at the picture yourself if
you can, or ask the user to describe it.

| In `problems` | Fix |
|---|---|
| `no_sd` | Card not seated, or not FAT32 (S2) |
| `sd_error` | The card was found but cannot be used. Reseat it, then try another card. |
| `time_not_synced` | Still there after 2 minutes: see *Clock not set* in section 9 |
| `not_recording` | Shown for the first minute, and for as long as the clock is not set, even though video is being written. Fix the clock first. |
| `camera_fail` | Unplug. Reseat the camera flex cable (contacts toward the board) and the module. |
| `wifi_weak` | Signal below −80 dBm. Move the camera or the access point. |
| `not_configured` | No admin password yet. Finish S5. |

| In the picture | Fix |
|---|---|
| Green or tinted | Normal for the first few seconds after boot |
| Upside down, sideways or mirrored | Change the orientation under the live view. The default, *rotated 180°*, suits the printed case. |

## S7. Connect a model (optional)

Recording, live view and clips work without a model. Captions need an OpenAI API
key. Watch questions ("nouls") need a JEV key from TypeSafe. The camera calls
`api.openai.com` and `api.typesafe.ai` itself; the endpoint cannot be changed
yet. Asking questions in plain language is not on the camera yet: the registrar
does it ([README.md](README.md)), or your editor through S10.

The companion has no page for this yet, so it takes the camera's API. Masked
frames leave your network once indexing is on; make sure the user knows.

**Make an API token.** The user runs this in their own terminal. It asks for the
camera password in a hidden prompt and saves the token in a file only they can
read:

```bash
CAM=http://cambot-ab12.local
python3 - "$CAM" "editor on my laptop" "$HOME/.cambot-token" <<'EOF'
import getpass, json, os, sys, urllib.request
camera, name, path = sys.argv[1:]
body = json.dumps({"password": getpass.getpass("Camera password: "), "name": name})
request = urllib.request.Request(camera + "/api/v1/tokens", body.encode(),
                                 {"Content-Type": "application/json"})
token = json.load(urllib.request.urlopen(request))["token"]
with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
    f.write(token)
print("Token saved in", path)
EOF
```

Then, in bash or zsh, load it and define a helper that keeps it off the command
line:

```bash
export CAMBOT_TOKEN="$(cat "$HOME/.cambot-token")"
camapi() { curl -sS -H @<(printf 'Authorization: Bearer %s' "$CAMBOT_TOKEN") -H 'Content-Type: application/json' "$@"; }
```

**Save the key and turn captions on.** The user sets `CAMBOT_MODEL_KEY` in
their own shell first:

```bash
printf '{"key":"%s"}' "$CAMBOT_MODEL_KEY" | camapi -X PUT "$CAM/api/v1/keys/openai" --data-binary @-
camapi "$CAM/api/v1/settings" -d '{"indexing":{"enabled":true,"daily_cap":2000}}'
```

**Expect:** after something moves in front of the camera,
`camapi "$CAM/api/v1/index/latest"` shows a record with a caption.

| If it fails | Fix |
|---|---|
| No captions | `camapi "$CAM/api/v1/health"` shows the last model error under `model`, and how many frames were used today |
| No records at all | Indexing needs the SD card and a set clock (S6) |
| Captions stopped after a restart | Indexing is always off after the camera restarts, so it never starts spending by itself. Send the settings call again. |
| HTTP 401 from the API | Wrong or revoked token. The camera password is not accepted as a token. |

`daily_cap` limits indexed frames per day (5000 if you do not set it). At the
cap, captions and watch questions stop until 00:00 UTC; recording goes on.

## S8. Describe the scene and what to watch for

The scene description opens the caption prompt, and the watch questions are
scored on every indexed frame. They make search accurate. Write them with the
user.

```bash
camapi "$CAM/api/v1/settings" -d '{"scene":"Overhead view of a liquid handler. Tip racks are on the left, a 96-well plate is in the middle, and the trash is top right."}'
camapi "$CAM/api/v1/nouls" -d '{"name":"tip_pickup","label":"Tip pickup","instructions":"Is the pipette picking up a tip from a rack?"}'
```

The scene can be up to 400 bytes. There can be 8 watch questions, each with up
to 4 example images. Watch questions need the JEV key
(`PUT /api/v1/keys/jev`, as for OpenAI) and their own switch:

```bash
camapi "$CAM/api/v1/settings" -d '{"indexing":{"watch":true}}'
```

**Expect:** the Timeline tab in the companion shows captions and a score lane
for each watch question after a few minutes of activity.

## S9. Mount and aim

1. Choose a foot: the **screw clamp** for edges up to 35 mm, the **magnet puck**
   for steel, or any GoPro-style mount.
2. Join the foot to the camera's knuckle with the M5 bolt, leaving it loose.
3. Open the **Live** tab in the companion, turn on the aim grid, and aim the
   camera. Then tighten the bolt.

**Placement rules:**

- Frame the work area tightly. Keep the robot's key action, such as the tip
  rack, in the middle third of the image.
- Keep bright windows and lamps out of the frame; backlight ruins exposure.
- Point the antenna end (top of the case) away from metal, and keep it at least
  10 mm clear of steel surfaces. Check that `/health` does not
  list `wifi_weak` after mounting.
- Do not cover the side vents.

**Agents:** fetch a snapshot after mounting and confirm the watched objects are
visible and in focus.

## S10. Add the camera to your editor (MCP)

Use the API token from S7, or make one the same way. Add this to
`.cursor/mcp.json` (project) or `~/.cursor/mcp.json` (global). Other editors
take the same URL and header in their own format:

```json
{
  "mcpServers": {
    "cambot-ab12": {
      "url": "http://cambot-ab12.local/mcp",
      "headers": { "Authorization": "Bearer ${env:CAMBOT_TOKEN}" }
    }
  }
}
```

The token is referenced through an environment variable, so it is never written
into the file. Export `CAMBOT_TOKEN` (S7) in the shell that launches the editor.
It is an API token (`cbt_...`), not the camera password: the camera never
accepts its password as a Bearer value.

**Expect:** the editor lists tools such as `get_status`, `inspect_window` and
`make_clip`. Test it by asking the agent: *"Using cambot-ab12, what did it see
five minutes ago?"* The agent should show recorded pictures with the times they
were taken. Captions (`search_index`) exist only while indexing is on.

## 9. Troubleshooting

### Forgotten camera password ⚠

The password cannot be read back, but someone at the camera can set a new one.
Wi-Fi, settings and recordings are kept. **Every API token is revoked**, so
other computers, editors and scripts have to be added again. Agents: ask first.

1. In the companion, choose **Add**, then **Forgot the password? Reset it with
   the BOOT button**.
2. **User does:** press and release **BOOT** while the camera is running. Do not
   press RST, and do not hold BOOT while powering on (that starts download mode).
3. Within 2 minutes, choose the new password in the form.

A setup link or code does not work on a camera that already has a password.

### Clock not set

The camera has no battery for its clock, so it needs the time after every start.
It tries the router's NTP server, `pool.ntp.org` and `time.google.com`, and after
30 seconds the `Date` header of a few plain-HTTP sites. `/health` shows
`time_not_synced`, and the serial log shows `time=http_fail` lines, when none
answers.

Until then video is still written, but captions, watch questions and the
Timeline wait. The video is dated correctly if the clock is set before the
camera restarts.

Fix it by letting the camera reach NTP (UDP port 123) or plain HTTP (TCP port
80). The companion does not set the clock yet. To set it by hand until the next
restart, with the helper from S7:

```bash
camapi "$CAM/api/v1/time" -d "{\"epoch_s\":$(date +%s)}"
```

### Camera not found

Work down this list:

1. The computer and the camera must be on the same network. Guest networks, VPNs
   and "client isolation" keep them apart.
2. Finding cameras by name needs a network that allows mDNS. On macOS, `dns-sd -B _cambot._tcp` shows what the computer sees.
3. Add the camera by IP address instead. Get the address from the router, or
   over USB from the `wifi=ip=` line in the serial log when the camera starts.
4. No `wifi=ip=` line means it is not on Wi-Fi: see the `reason=` rows in S5. If
   the network changed, run `improv_wifi.py` again; the password, settings and
   recordings stay.

If the router gives a saved camera a new address, the companion looks for it by
name and updates the address itself. Where mDNS is blocked, forget the camera
and add it at the new address.

### Other problems

| Symptom | Likely cause | Fix |
|---|---|---|
| Board resets whenever a serial monitor opens | Monitor attached to the OTG port | Use the TTL port for logs |
| Upload fails at 460800 or 921600 | CH340 limit on this board | Use 115200 |
| Adding the camera fails because it has too many tokens | The camera holds 8. Forgetting a camera in the companion does not free its token. | ⚠ `camapi "$CAM/api/v1/tokens"` lists them by name; `camapi -X DELETE "$CAM/api/v1/tokens/<id>"` revokes one |
| Lost token | Tokens are shown once | Make a new one (S7) and revoke the old one ⚠ |
| Index stopped, recording fine | The camera restarted, or the daily cap was reached | See S7 |
| Live view says it is paused | The camera is reading a recording or answering another request | It resumes on its own |
| The Timeline has no picture for a time | Nothing was recorded within 60 seconds of it. A restart loses about the last 2 seconds, plus the time the camera takes to start | Pick a time inside a recorded stretch |
| The Timeline says the camera could not read the picture from its SD card | The card is loose or failing | Try again. If it keeps happening, check the serial log for `footage=fail`, then reseat or replace the card |
| Clips stutter in the browser | Wi-Fi throughput | Use **Download clip** in the Timeline and play the file |
| Random reboots | | Report it with the serial log from before the reboot |

## Appendix A. Log keys

The TTL log at 115200 uses `key=value` records, so it can be grepped:

| Key | Values |
|---|---|
| `boot` | `HELLO cambot`, firmware version, board, id |
| `config` | `empty...` (nothing saved yet), `seeded source=secrets.h` |
| `auth` | `password=set` or `unset`, `tokens=N`; `boot_pressed` |
| `camera` | `ok pid=0x3660`, `fail err=...` |
| `sd` | `ok size_gb=29.7`, `none err=...` (no card, or not FAT32) |
| `recording` | `ok frames=... synced=yes` or `no`, `fail err=...`, `repaired kept=...` (a minute cut off by a restart was repaired), `sync_late`, `off (no camera)` |
| `footage` | `fail err=...` or `fail what=...` (a recorded picture or clip could not be read from the card) |
| `wifi` | `connecting`, `ip=...`, `disconnected reason=N`, `unset` (no network saved; waiting for setup) |
| `improv` | `serial` (Improv setup is listening on the USB port) |
| `setup` | `link_ready` (a new one-time setup link was made; the code is never logged), `password_set via=code` or `boot`, `refused reason=...` |
| `mdns` | `ok host=cambot-XXXX.local service=_cambot._tcp configured=0` or `1` |
| `time` | `start`, `synced source=...`, `http_fail`, `http_retry in_s=...`, `companion result=...` |
| `index` | `ok t=...`, `paused frames_today=...` (daily cap), `dropped` |
| `jev` | `fail...` |
| `register` | `ok`, `fail`, `off` (development builds with a registrar URL only) |

## Appendix B. Planned, not built

None of these exist yet. They are listed so that nobody mistakes them for
missing software on their computer.

| Planned | Use today |
|---|---|
| `cambot doctor` | The *Expect* checks in each step |
| `cambot ports`, `cambot flash` | `esptool` or `idf.py` (S3, S4) |
| `cambot provision`, Wi-Fi setup over Bluetooth or in a web page | `firmware/tools/improv_wifi.py` (S5) |
| Holding BOOT for 5 seconds to open a `Cambot-Setup-XXXX` network | USB (S5) |
| `cambot status`, `snap`, `logs`, `live` | `/health`, the companion, the serial log |
| `cambot sd format` | Format on a computer (S2) |
| `cambot config`, `profile`, `token`, `mcp-config` | The API (S7, S8, S10) |
| `cambot ask`, `events`, `pull`, `export` | The companion's Timeline; your editor (S10) |
| `POST /api/v1/marks` for a robot to label its steps | Nothing yet |
