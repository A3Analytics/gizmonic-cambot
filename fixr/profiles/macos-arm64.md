# macOS arm64 setup notes

Read [`fixr/SETUP.md`](../SETUP.md) section 0 first. This file is the
contributed record for the computer in
[`macos-arm64.json`](macos-arm64.json).

**Contributing profiles.** If your install differs (Linux, Windows, another
macOS version, different Python layout, ESP-IDF path, serial device naming),
add `profiles/<id>.json` and `profiles/<id>.md` with useful tips, leave every
secret out, and open a pull request so other agents can reuse them.

The schema is
[`host-profile.schema.json`](../schema/host-profile.schema.json).

## This computer (example)

| Fact | Value |
|---|---|
| Machine | macOS on Apple Silicon (arm64), zsh |
| `python3` on PATH | Often still 3.9.x from Command Line Tools |
| Interpreter to use | Homebrew `/opt/homebrew/bin/python3.13` when PATH Python is too old |
| PlatformIO | Optional; not required for the ESP-IDF path |
| ffmpeg | Homebrew |
| esptool | Inside the ESP-IDF / Espressif Python env, not always on PATH. Without ESP-IDF, `pip install esptool` in a Python 3.13 venv works |
| `cambot` | Install the companion from `companion/` (SETUP.md S1); it has no subcommands |
| LAN | Wi-Fi interface `en0`; detect the current IPv4 at setup time |
| Wi-Fi name | Ask the user; must be 2.4 GHz WPA2 or WPA3 Personal |
| Companion | port 8766, on this computer only |
| Registrar (development only) | port 8765 |
| Time zone | Chosen in the companion; only the registrar reads `CAMBOT_TZ` or `TZ` |

`python3` on PATH may fail the setup guide’s 3.10 requirement. Prefer the
Homebrew interpreter by full path when that happens.

## Secrets

Never print, log, echo, or commit the Wi-Fi password, the model API key, or
the camera password or token. The profile stores environment variable names only.

If a secret shows up in command output or in the chat, tell the user and do
not copy it into a file.

The user sets these in their own shell, or types them into a hidden prompt:

```bash
export CAMBOT_WIFI_PASSWORD
export CAMBOT_MODEL_KEY
```

## Ask before provisioning

Do not guess these:

- Wi-Fi SSID (2.4 GHz) and password
- IANA time zone
- One or two sentences describing what the camera watches
- Model base URL, model name, and API key. Recording works without a model, and
  today's firmware captions only with OpenAI.

Also ask before formatting an SD card, erasing flash, or rotating a token
(resetting the password with BOOT revokes them all).

## Programming environment

The repository plan (`docs/src/firmware-repo-plan.md`) says the firmware is an
**ESP-IDF 5.x** project written in **C**. It is not MicroPython. PlatformIO is
optional and unused in the current path.

This example used **ESP-IDF v5.5.6** at `~/esp/esp-idf`. `install.sh` can pick
an older PATH Python; cmake and ninja may need Homebrew. esptool.py lives in
the IDF virtualenv.

The firmware is `firmware/`. Build it without `firmware/main/secrets.h`, as
`SETUP.md` S4 says. Camera pins are the FORIOT map in `firmware/main/bringup.c`.

```bash
. "$HOME/esp/esp-idf/export.sh"
cd firmware
idf.py build
idf.py -p /dev/cu.usbserial-XXXX -b 115200 flash monitor
```

Use **115200**. `idf.py` may suggest 460800; this board’s CH340 drops at that
speed.

**Expect** on the TTL log:

```text
boot=HELLO cambot fw=setup board=foriot_s3cam id=cambot-XXXX
chip=esp32s3 cores=2 rev=... flash_mb=16 psram_mb=8
camera=ok pid=0x3660 bytes=... width=640 height=480
wifi=unset (no SSID saved; waiting for setup)
```

Then join Wi-Fi and choose the password as in `SETUP.md` S5. Leave the serial
monitor first (Ctrl+]). `improv_wifi.py` needs `pyserial`, which the ESP-IDF
Python has, so run it in the terminal where you sourced `export.sh`.

`psram_mb=0` means the octal-PSRAM settings did not take. `camera=fail` means
the flex or the module needs to be reseated. Flashing replaces the firmware; a
Cambot that was already set up keeps its settings.

## Programming cable

Plug a USB-C **data** cable into the port labeled **TTL**. That port is the
CH340 serial link, VID `1a86`, and it is the one used for flashing and logs.
The baud rate on this board is **115200**.

The OTG port is the ESP32’s native USB, VID `303a`. Opening it resets the
chip. Programming and serial logs use the TTL port only.

Physical work belongs to the user. Say what to plug in, then wait.

With the board unplugged, the microSD card goes in the slot on the back,
contacts facing the board, until it clicks.

## Tips that mattered on this architecture

1. **Python.** Default `python3` can be 3.9.x, too old for the companion and for
   FIXR. Use Homebrew 3.13 to make the companion's environment:
   `/opt/homebrew/bin/python3.13 -m venv companion/.venv`.
2. **Serial.** TTL device names look like `/dev/cu.usbserial-XXXX` and change
   on replug. A first `wifi=disconnected` is not a failure if `wifi=ip=...`
   follows.
3. **Finding the camera.** `dns-sd -B _cambot._tcp` lists cameras that this Mac
   can see by mDNS.

## Registrar (development only)

You do not need this to set up or watch a camera. [`fixr/README.md`](../README.md)
says what it is still for, how to build the firmware for it, and which token it
needs. Check the profile, then start it:

```bash
/opt/homebrew/bin/python3.13 fixr/registrar/serve.py --check
export CAMBOT_TZ=America/Los_Angeles
/opt/homebrew/bin/python3.13 fixr/registrar/serve.py
```

The process prints `camera_password=set` or `camera_password=missing`, never the
value. The registration URL it prints includes this computer’s current LAN
address. Give that URL to `CAMBOT_REGISTRAR_URL` in `secrets.h`. Detect the
address again at setup time; do not trust a stale IP in a profile. Restart the
registrar after `fixr/run/secrets.env` changes, or frame requests return 503.

## After the board is connected

Follow `fixr/SETUP.md` from S3. Stop after two failed attempts at the same step
and report what you saw. Update `install_notes` in the profile with `ok`, `failed`, `skipped`, or `untested`.
If your notes would help another architecture, open a pull request.
