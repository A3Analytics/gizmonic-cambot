---
title: "Gizmonic Cambot: software architecture"
subtitle: "Firmware, host libraries, registrar, API and remaining work"
author: "Gizmonic Cambot project · Apache-2.0"
date: "Plan rev C · December 2026"
---

## 1. Goals

- Record continuously to microSD in a rolling buffer, and never lose recording
  because of indexing, queries or network trouble.
- Build a semantic index of activity on the device with cloud (or LAN) vision
  models, within a hard daily budget. Post-MVP, agents outside the camera can
  run that inference instead and write it back (section 16).
- Answer natural-language questions from a LAN host that keeps an index
  history, and expose search/inspect tools on the camera through REST and MCP.
- Set up from a fresh board to a camera on the network by following
  `fixr/SETUP.md`, driven by a person or by a coding agent.
- Support more than one camera board through board-support packages (today:
  the FORIOT ESP32-S3-CAM pin map in `firmware/main/bringup.c`).

**Non-goals for v1:** audio, H.264, cloud video storage, face recognition,
exposure to the public internet, enterprise Wi-Fi.

## 2. Repository layout (as built)

One monorepo, `gizmonic-cambot`. Firmware, companion app, host tests,
registrar, docs and CAD live together. Names below match the tree today; aspirational folders from the
October plan that are not present are listed in section 12.

```text
gizmonic-cambot/
├── README.md
├── AGENTS.md
├── pyproject.toml         host test package `cambot-host`
├── assets/                README artwork
├── fixr/
│   ├── SETUP.md           agent-readable setup guide (canonical)
│   ├── README.md
│   ├── profiles/          per-computer JSON + notes (worked examples)
│   ├── schema/            host-profile and camera-registration schemas
│   └── registrar/         development web UI: nouls, switches, ask (being replaced)
├── companion/             the `cambot` app: find, set up, live view, Timeline
├── firmware/              ESP-IDF 5.x project (`cambot_bringup`)
│   ├── main/              bring-up: Wi-Fi, HTTP, setup page, health, time and settings routes, optional secrets.h seed (dev-seed builds also register)
│   ├── tools/             improv_wifi.py (Wi-Fi over USB), check_app_size.py, package_release.py
│   └── components/
│       ├── auth/          admin password, API tokens, setup code, rate limit
│       ├── config/        settings in NVS, field table and validation
│       ├── improv/        Improv serial codec and UART task
│       ├── health/        health status, JSON and HTML (ESP-IDF-free)
│       ├── httpwork/      worker task for slow requests; pauses live view meanwhile
│       ├── recorder/      capture loop, segments, HTTP, MCP, indexer task
│       ├── index/         motion, keyframe, grayscale helpers
│       ├── llm/           OpenAI, Anthropic, JEV body builders + HTTP
│       ├── privacy/       face masking on egress (build flag, section 14)
│       ├── store/         frame index (idx), finding recorded frames, repairing a cut-off minute
│       └── timebase/      clock: NTP, HTTP Date fallback, companion time, time zone table (timesync.c and tz.c host tested)
├── host/
│   ├── cambot_store/      card format, time queries, HTTP client helpers
│   ├── cambot_index/      host-side indexer contract (ported on-device)
│   ├── cambot_models/     OpenAI, Anthropic, JEV adapters
│   └── cambot_mcp/        MCP tool definitions shared with tests
├── hardware/
│   └── cambot-minimum-petg-kit/   PETG case + arms + magnet foot
├── docs/                  white paper, this plan, mechanical spec, API spec
│   └── api/               camera-openapi.yaml: the camera API contract
├── test/
│   ├── host/              Python + C unit tests
│   ├── companion/         companion app against fake cameras
│   ├── contract/          live-camera checks against docs/api (CAMBOT_HOST)
│   └── hil/               hardware-in-the-loop helpers
```

**Why ESP-IDF rather than Arduino.** Cambot needs FreeRTOS task priorities, the
IDF HTTP server with several concurrent sockets, SDMMC/FATFS tuning and room
for OTA later. The FORIOT pin map, `CAMERA_GRAB_LATEST`, and OV3660 warm-up
live in the bring-up firmware. PlatformIO is optional and unused in the
current path.

## 3. Runtime architecture

| Task / role | Core | Job |
|---|---|---|
| `recorder` | Prefer 1 | Grab VGA JPEG, copy to PSRAM, append segment + idx, eviction |
| `indexer` | Prefer 0 | Motion score, keyframe policy, GPT/JEV calls, JSONL index/events |
| `httpd` | 0 (with Wi-Fi) | REST, MCP, frame and clip serving |
| `httpwork` | any | Runs slow requests one at a time: recorded frames, clips, the noul test, MCP. The live view answers 503 `paused` meanwhile (section 14.7) |
| `privacy` | 1, priority 2 | Face detection and masking for outbound frames, on by default (section 14) |
| Companion (laptop) | — | Finding cameras, first-run setup, live view, SQLite index history, Timeline |
| Registrar (laptop, development) | — | Noul editor, indexing switches, ask, perf/dev switches |

**Rule:** the recorder never waits on the model. If the SD card stalls, capture
drops frames and counts them. If the indexer falls behind, keyframes are
dropped. HTTPS to OpenAI or TypeSafe must not hold the camera mutex.

**Defaults today:** `FRAMESIZE_VGA`, `capture_ms = 200` (~5 fps). High
performance mode keeps that pace, flushes the card less often and tells the
registrar to poll the live frame every 0.5 s. Flag file:
`/sdcard/cambot/high_perf`.

**Memory:** 8 MB PSRAM holds camera buffers, JPEG copies for indexing and HTTP
bodies. **Flash:** `firmware/partitions.csv` holds two 6 MB app slots
(`ota_0`, `ota_1`), a 64 KB NVS, OTA data and a 64 KB core dump partition.
The bootloader rolls back to the previous slot if a new image never marks
itself valid; `bringup.c` marks it valid once the camera, web server, recorder
and masking have started. Updates over Wi-Fi (M5) are not built yet. A board
flashed with the older single-slot table needs one full erase before its first
flash with this table, which clears its stored Wi-Fi settings and token.

## 4. Storage format on the SD card

Root: `/sdcard/cambot` (`CAMBOT_ROOT`). Host libraries and on-device code share
the same layout ideas; the camera is authoritative for what is on the card.

```text
/sdcard/cambot/
  rec/YYYY-MM-DD/HH/
    YYYY-MM-DDTHH-MM-SSZ.mjpg     concatenated JPEG frames, ~60 s
    YYYY-MM-DDTHH-MM-SSZ.idx      binary frame index (incl. motion milli)
    YYYY-MM-DDTHH-MM-SSZ-redated.{mjpg,idx}   footage from before the clock was set, re-dated
  rec/unsynced/b<8 hex>.{mjpg,idx}  this boot's footage while the clock is unset
  index/YYYY-MM-DD/HH.jsonl       one keyframe record per line
  events/YYYY-MM-DD.jsonl         merged events
  nouls.json                      JEV questions (+ legacy watch.json read)
  nouls/<name>/…                  example JPEGs (≤ 80 KB each)
  high_perf                       present / content selects perf mode
```

**Index record (representative):** caption, objects, actions, robot state,
motion, segment id, optional JEV `watch` map, optional boxes and alert
metadata. Exact fields follow the host indexer contract in
`host/cambot_index/pipeline.py` and the on-device writer in
`firmware/components/recorder/indexer.c`. A planned MVP change writes a record
for every keyframe, with or without a model, and leaves out fields no model
produced (section 16.2).

**Frame index record:** 18 bytes, little-endian: `t_ms` (u64, Unix ms),
`offset` and `length` (u32) into the `.mjpg`, `motion_milli` (u16). Frames
recorded before the clock is set carry milliseconds since boot with the top
bit of `t_ms` set (older firmware wrote 0); readers skip both. Each boot
writes its undated frames to its own `rec/unsynced/b<random>` file. When any
source sets the clock (section 9a), a low-priority task rewrites those times
to Unix ms and moves the pair into the hour folder of the first frame as
`<first frame>Z-redated`, where the API, MCP tools and eviction find it.
Undated files from boots that never got a clock stay in `rec/unsynced/`, are
never served and are not evicted yet (TBV).

**Restarts and power cuts:** FATFS writes a file's size only on sync or close,
so the recorder syncs the open minute every 2 s, the pictures before the
index. A cut should cost about the last 2 s, not the whole minute. Before
appending to files that already exist (a restart within the minute, or a
failed write), it cuts off a torn last index record and any records that point
past the picture data.

**Eviction:** when free space is low, delete the oldest hour under `rec/`.
Recording continues if indexing is paused by budget or by the registrar's Dev
mode.

**Card:** FAT32, high-endurance recommended. Mount in 1-bit SDMMC on CLK 39,
CMD 38, D0 40 (FORIOT ESP32-S3-CAM map).

## 5. Indexing pipeline (on device)

1. **Motion.** Grayscale, shrink, mean absolute change → 0..1 stored as
   thousandths in the frame index, for every frame, also while indexing is
   off. A minute is summed up by its peak: an average over about 200 frames
   hides a movement of a second. The change is averaged over the whole
   picture, so small movements score low. Scored from copies of one OT-2
   run's pictures (15 Dec 2026, 480×640): nothing obvious moving 1 to 2
   thousandths, pipette movements 3 to 12, the gantry crossing the picture
   35 to 157. The minute peaks on the camera's card agree: 2 to 3 in still
   minutes, 99 and 156 in the two minutes when the gantry crossed.
2. **Keyframe.** First frame; then every ~3 s while motion stays above
   threshold; else every ~60 s.
3. **GPT** (optional). Caption keyframe with `gpt-4.1-mini` into structured
   JSON.
4. **JEV** (optional). One System One request per keyframe with live frame,
   noul list, examples, optional box question. Camera calls TypeSafe; the
   registrar does not.
5. **Persist.** Append JSONL under `index/`; merge events; keep a RAM recent
   window for MCP `search_index` / ask sync.
6. **Budget.** The daily frame cap (`daily_cap`, 5000 by default) pauses the
   indexer only, until 00:00 UTC. (Requirement I-4 asks for local midnight.)

Both switches are off after every boot and are not stored, so a restart never
starts spending. Nothing is indexed until the clock is set (section 9a).

Nouls are yes/no questions with up to four example images, optional box
geometry when score ≥ 0.5, optional colors for registrar overlay, and optional
HTTPS webhooks that fire on edge into yes or no. Managed via
`GET`/`PUT /api/v1/nouls` and example routes under `/api/v1/nouls/...`.

## 6. Model adapters

| Adapter | Where | Notes |
|---|---|---|
| OpenAI-compatible | Firmware `llm` + `host/cambot_models` | Captions / ask |
| Anthropic | Firmware + host | Messages API path exists |
| JEV / TypeSafe | Firmware + host | Noul scoring on camera |

Model keys are stored settings (`openai_key`, `anthropic_key`, `jev_key` in
NVS, section 9), seeded from `CAMBOT_MODEL_KEY`, `CAMBOT_ANTHROPIC_KEY` and
`CAMBOT_JEV_KEY` in the optional `secrets.h`. Registrar ask uses
`CAMBOT_MODEL_KEY` from the environment or `fixr/run/secrets.env`.

## 7. MCP tools (on camera)

`POST /mcp` speaks Streamable HTTP / JSON-RPC. `tools/list` returns each
tool's name, description and input schema, as listed under `x-mcp-tools` in
`docs/api/camera-openapi.yaml`. Tools implemented on device:

| Tool | Purpose |
|---|---|
| `get_status` | Camera / storage snapshot |
| `list_recordings` | Minutes with video on the card in a range |
| `search_index` | Search the **RAM recent** index window |
| `read_index_page` | Page deeper history from the card |
| `inspect_window` | Up to 6 recorded pictures from a time window, each with the time it was taken |
| `make_clip` | Clip URL (`clip.mjpg`) |
| `get_live_frame` | Current JPEG |

Host package `host/cambot_mcp` mirrors the tool list for tests. Full on-board
agent loop and `POST /api/v1/ask` are still planned; today **ask** runs in
`fixr/registrar/serve.py` against SQLite history synced from the camera.

## 8. HTTP API (v1, as implemented)

The contract is `docs/api/camera-openapi.yaml` (OpenAPI 3.1, requirement T-3):
routes, auth, the `X-Cambot-*` headers, JSON schemas and the MCP tools. Change
it in the same pull request as the firmware; `test/contract/` checks a live
camera against it. The table below is a summary.

Auth: `Authorization: Bearer <API token>` on protected routes (X-1). Each
client gets its own named token (`cbt_` and 32 hex digits) from
`POST /api/v1/tokens` with the admin password; tokens are listed and revoked
by id. The admin password is used only to log in and at setup, never as a
Bearer value. `GET /`, `GET /health`, `GET /api/v1/ping`,
`GET /setup`, `POST /api/v1/setup` and `POST /api/v1/tokens` need no token;
setup takes the one-time setup code or a BOOT press instead, and login takes
the password. Wrong passwords are rate limited for the whole camera (X-2):
5 free, then 1 s, 2 s, 4 s ... up to 60 s between tries, answered 429 with
`Retry-After`. Unauthenticated routes never return a picture, caption, index
text, key, token or network detail beyond the Wi-Fi RSSI.

| Method and path | Returns |
|---|---|
| `GET /` | Health as a small HTML page (no script) with the next step: set up the camera, or open the cambot app for live view |
| `GET /health` | Coarse health, no token: `status` (`ok`, `degraded`, `setup`), `problems`, id, name, firmware, uptime, RSSI, time synced and `time_source` (`ntp`, `http`, `companion`, `none`), SD present/ok/free, camera ok, recording and frame rate, face masking, configured |
| `GET /api/v1/health` | Everything in `/health` plus indexing and watch switches, hours of video kept, indexed frames today against the daily cap, last model error, memory, `keep_on`, and `alerts` (counts sent and failed, the last sent and the last failure: time, noul, yes or no, HTTP status, milliseconds from picture to reply, error; never the address) (companion Health page, A-11/P-4) |
| `POST /api/v1/time` | `{epoch_s, ms?}` from the companion's clock (P-4). Applied when the clock is unset, or more than 1 s off a clock set by HTTP or the companion, or more than 60 s off NTP. 200 `{result, applied, source, offset_ms}`; 400 `body` or `time` (before 2026 or from 2100) |
| `GET /api/v1/ping` | Liveness, id, firmware version and whether a password is saved (`{"ok":true,"id":"cambot-ab12","fw":"...","configured":true}`) |
| `GET /setup` | Setup page: reads the code from `#code=...`, asks for the admin password twice |
| `POST /api/v1/setup` | `{code?, password, token_name?}` sets the admin password (10 to 64 characters, no spaces) and revokes every token. Proof is `code`, or with no code a BOOT press in the last 2 minutes. Once a password is saved only the BOOT press works (recovery); a code gets 409 `{"error":"configured"}`. With `token_name` it also returns a first token once. 200 `{"ok":true,"id":...}`, 403 `{"error":"code"}` or `{"error":"boot"}`, 400 `{"error":"password"}`, `"name"` or `"body"` |
| `POST /api/v1/tokens` | Log in: `{password, name}` makes a named token. 201 `{id, name, created, token}` (the value is shown only here), 401 wrong password, 429 rate limited, 409 `full` (8 tokens) |
| `GET /api/v1/tokens` | Token names, ids and created times, never values; `current` marks the caller's |
| `DELETE /api/v1/tokens/{id}` | Revoke a token. 204, or 404 |
| `GET /api/v1/frame.jpg` | Live JPEG, masked. 503 with `X-Cambot-Live: paused` and `Retry-After: 1` while a slow request runs |
| `GET /api/v1/status` | Wi-Fi, time, SD, recording, perf, indexing flags, `privacy` counters |
| `GET /api/v1/recordings?from&to` | Minutes recorded since boot (the last 12 hours at most, from RAM): `[{minute, frames, motion_max}]`. `motion_max` is the highest motion of the minute's frames, 0 to 1, whether or not indexing is on; the first minute since a restart has none, because RAM holds only part of it |
| `GET /api/v1/recordings/motion?from&to` | `{errors, minutes}` with the same rows read from the index files on the card, so also for video from before a restart or an older firmware. At most 60 minutes a request, else 400; 503 when nothing could be read. `errors` counts files that could not be read. Runs as a slow request |
| `GET /api/v1/frame/{t}.jpg` | Recorded frame nearest to `t`, at most 60 s away; `X-Cambot-Time` says when it was taken. 404 when there is none, 503 when the card could not be read or the picture could not be masked |
| `GET /api/v1/clip.mjpg?from&to` | Replay window as MJPEG. 404 when it has no frames, 503 when none could be read |
| `GET /api/v1/index/latest` | Newest index record (registrar caption card) |
| `GET`/`POST /api/v1/indexing` | GPT indexing switch |
| `GET`/`POST /api/v1/jev` | JEV indexing switch |
| `GET`/`PUT /api/v1/nouls` | The whole noul list (read, replace) |
| `POST /api/v1/nouls` | Add one noul. 201, 409 `exists` or `full` (8), 400 `{"error":"noul","detail":...}` |
| `GET`/`PUT`/`DELETE /api/v1/nouls/{name}` | One noul; delete also removes its example images |
| `POST /api/v1/nouls/test` | `{name}` or `{noul}`: JEV scores the noul on the masked live frame, no alert, nothing stored. Blocks up to 45 s. 409 `no_key` without a JEV key; 502 `{"error":"model","reason","status"}` with reason `network`, `key`, `credit`, `limit`, `not_found`, `server`, `request` or `reply` |
| `GET`/`PUT`/`DELETE /api/v1/nouls/{name}/examples/{id}` | Example JPEGs |
| `GET`/`POST /api/v1/settings` | Settings page (P-1): name, tz, scene, orientation, face_mask, face_model, and `indexing` (enabled, watch, keep_on, active_s, idle_s, motion_min, caption_model, daily_cap). POST takes any subset, checks everything first; 400 `{"error":"invalid"\|"unknown","field":...}` |
| `GET /api/v1/timezones` | IANA zones the camera can use (`components/timebase/tz.c`) |
| `GET /api/v1/keys` | Model keys (P-2): `set` and, for keys of 16+ characters, `last4`. Never a value |
| `PUT`/`DELETE /api/v1/keys/{openai,anthropic,jev}` | Set `{key}` or clear a key; applies at once |
| `GET`/`POST /api/v1/orientation` | Image orientation: `rotate180` (default), `normal`, `flip`, `mirror` (by the sensor), `rotate90`, `rotate270` (turned as frames leave the camera) |
| `GET`/`POST /api/v1/privacy` | Face masking switch and counters |
| `GET`/`POST /api/v1/perf` | High performance mode |
| `POST /mcp` | MCP endpoint |

Dev-seed builds only (`secrets.h` present) still POST `/api/register` to
`fixr/registrar/serve.py` every 15 s when `CAMBOT_REGISTRAR_URL` is set; the
FIXR bench setup uses it to find the camera. Release builds never register
(S-9); the companion finds them by mDNS.

**Not implemented yet** (still in the October wishlist): live MJPEG stream
URL, `clip.avi`, `POST /api/v1/ask`, `POST /api/v1/marks`, `GET /api/v1/events`
poll, `POST /api/v1/ota`, SoftAP and Bluetooth Improv provisioning. (mDNS `_cambot._tcp` is done; see section 14.7.)

## 9. Provisioning and configuration (today)

- **Settings in NVS.** `components/config` keeps Wi-Fi, registrar URL, time
  zone and model keys in NVS namespace `cambot`, one string per field, with a
  schema version. The field table and validation are plain C with host tests
  (`test/host/c/test_config.c`). Boot logs which fields are set, never their
  values. With no SSID the camera starts Wi-Fi without joining (`wifi=unset`)
  and waits for setup.
- **Login and tokens.** `components/auth` (plain C, host tests in
  `test/host/c/test_auth.c`) keeps the admin password as PBKDF2-HMAC-SHA256
  (10,000 iterations, 16-byte random salt; about 1 s on the board) and up to
  8 named tokens as SHA-256 of 128-bit random values, in one blob in NVS
  namespace `auth`. `main/auth_http.c` stores it, checks Bearer tokens for
  every protected route (`/mcp` included) and serves `/api/v1/tokens`. With
  no admin password the camera refuses every API request except ping, health,
  setup and login. The old `api_token` config field is now only an input: a
  plain password left there by older firmware, or seeded from `secrets.h`, is
  hashed on boot (`auth=migrated`) and the plain copy cleared, so an existing
  camera keeps its password. Boot logs `auth password=set tokens=N`, never a
  value.
- **BOOT button.** GPIO0 is polled every 50 ms after boot. A press allows
  `POST /api/v1/setup` without a code for 2 minutes (`auth=boot_pressed`),
  for resetting a lost password with physical access. That revokes every
  token and keeps Wi-Fi, settings and recordings. The companion offers it
  ("Forgot the password?").
- **Improv serial.** `components/improv` speaks Improv Wi-Fi serial v1 on
  UART0 alongside the log, at 115200 (`improv=serial` at boot). It answers
  device info (Cambot, firmware version, ESP32-S3, camera id), current state,
  a network scan (strongest first, hidden networks skipped) and Wi-Fi
  settings. A new network is tried for up to 30 seconds and saved to NVS only
  if it joins; otherwise the camera reports `unable to connect` and rejoins
  the network it had. On success, and on every current-state request once on
  Wi-Fi, it returns `http://<ip>/setup#code=<code>`. The codec is plain C with
  host tests (`test/host/c/test_improv.c`). `firmware/tools/improv_wifi.py`
  is a command-line client: it lists networks, reads the Wi-Fi password at a
  hidden prompt or from `CAMBOT_WIFI_PASSWORD`, and prints the setup link.
- **Setup code.** 12 characters from a 32-symbol alphabet (no 0, O, 1 or I),
  valid for 30 minutes, used once, and cancelled after 5 wrong tries. Each new
  link replaces the last. It is sent only over USB, never on the network, and
  the setup page clears it from the address bar and history.
- **Optional `secrets.h` seed.** Copy `firmware/main/secrets.h.example` to
  `secrets.h` and fill it (SSID, Wi-Fi password, admin password, registrar
  URL, `CAMBOT_TZ`, optional model keys). On boot the camera copies it into
  NVS when NVS is empty or when `secrets.h` changed since the last seed (a
  hash is stored). Without `secrets.h` the build still succeeds and the camera
  boots unconfigured. Never commit the copy.
- **Flash.** ESP-IDF 5.x on the TTL UART (CH340) at 115200. Physical BOOT/RST
  steps are in `fixr/SETUP.md`.
- **Join.** Firmware joins the 2.4 GHz network and serves HTTP. A dev-seed
  build also POSTs `/api/register` to the registrar on a timer; a release
  build does not.
- **First-run setup** is in the companion (setup link, code or BOOT press), or
  on the camera's own `/setup` page. Steps are in `fixr/SETUP.md`.
- **Host secrets.** The Wi-Fi client reads `CAMBOT_WIFI_PASSWORD` or a hidden
  prompt. The registrar reads `CAMBOT_CAMERA_PASSWORD` (which must hold an API
  token, despite its name) and `CAMBOT_MODEL_KEY` from the environment or
  `fixr/run/secrets.env`.

- **mDNS.** The camera answers at `cambot-XXXX.local` and advertises
  `_cambot._tcp` with TXT `id`, `fw` and `configured`; the companion app finds
  it this way (section 14.7).

Planned: Bluetooth Improv in setup mode, SoftAP portal, factory reset,
changing the admin password while signed in, browser flasher.

## 9a. Clock (P-4)

The camera needs real time for segment names, the index and the daily
budget. Sources, in `components/timebase`:

1. **NTP**: the server the DHCP lease offers (option 42) in slot 0, then
   `pool.ntp.org` and `time.google.com` (`esp_netif_sntp` puts the public
   servers back after each new address, because lwIP clears them when DHCP
   offers one).
2. **HTTP Date**: if NTP has not answered after 30 s, `HEAD` three plain-HTTP
   connectivity checks (Google, Apple, Microsoft), add 500 ms (the header is
   truncated to the second) and half the round trip to each `Date`, and take
   the median. Retried after 30, 60, 120 ... up to 900 s; refreshed every 6 h
   while HTTP is the source.
3. **Companion**: `POST /api/v1/time` (rules in section 8). The camera side is
   done; the companion does not call it yet, so on a network that blocks NTP
   and plain HTTP the clock stays unset unless a script sends the time.

NTP replaces any other source when it answers. `/health` reports the source
as `time_source`. Parsing, the median, the backoff and the companion rules
are ESP-IDF-free in `timesync.c` (`test/host/test_timesync.py`).

Time zone: `tz` is an IANA name. The camera has no zoneinfo database, so
`tz.c` maps about 60 common zones to POSIX rules (checked against the host's
zoneinfo by `test/host/test_tz.py`); `POST /api/v1/settings` refuses others.

To check the fallbacks on a bench, build with
`SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.dead-ntp"`: NTP then goes to
an unroutable address, so only HTTP or the companion can set the clock.
Never ship that build.

## 10. Registrar (LAN host)

`fixr/registrar/serve.py` is a development tool, not part of the first public
release. The companion (`companion/README.md`) has replaced it for finding
cameras, setup, live view and history. The registrar is still the only UI for
nouls, the indexing switches and ask. It sees only cameras built with a
registrar URL in `secrets.h`, and it needs an API token, not the password
(`fixr/README.md`).

- Lists registered cameras; proxies `frame.jpg` and `index/latest` with the
  bearer token (never printed).
- Edits nouls and example images; toggles GPT indexing, JEV indexing, face
  masking, High performance and Dev mode (idle → turn indexing off).
- Draws noul boxes on the live image; charts recent scores.
- Syncs index lines into `fixr/run/index.sqlite` and answers questions with
  gpt-4.1-mini from that history so the camera stays reachable.

HIL helpers: `test/hil/jev_watch.py`, `perf_check.py`, `record_check.py`.

## 11. Testing

- **Host tests:** `pytest` over `host/cambot_*` and registrar UX
  (`test/test_registrar_ux.py`, model adapters, store/index/mcp).
- **C helpers:** motion and keyframe rules, idx (including re-dating), finding
  recorded frames, repairing a cut-off minute, request times, LLM
  body builders, config (settings validation), noul field rules, clock
  decisions, the time zone table, the Improv codec, passwords and tokens, and
  the busy rule for slow requests, under `test/host/c/`.
- **Companion:** `test/companion/` runs the app against fake cameras:
  adding, setup, BOOT reset, address changes, live view, history and Timeline.
  The picture panel's script runs in node (skipped without it).
- **Health builder:** `components/health` (status, problems, JSON and HTML
  for `/`, `/health` and `/api/v1/health`) is ESP-IDF-free;
  `test/host/test_health.py` runs its C test and validates its JSON against
  the OpenAPI schemas.
- **Contract suite:** `test/contract/` checks a live camera against
  `docs/api/camera-openapi.yaml` (ping, health, tokens, settings, keys, time,
  nouls and the noul test, MCP `tools/list`). Every check that changes the
  camera puts it back: settings field by field, a test key only in an empty
  slot and cleared again, the clock only ever sent the laptop's own time,
  and the noul list restored. It runs only when `CAMBOT_HOST` is set; the API token
  comes from `CAMBOT_TOKEN` or the companion's token store and is never printed:
  `CAMBOT_HOST=cambot-ab12.local python -m pytest test/contract`.
- **HIL:** manual scripts against a flashed board and a running registrar.
- **CI:** `.github/workflows/ci.yml` runs the host tests and builds the
  `release` and `dev-seed` firmware on every pull request and on `main`,
  with the app size check. Tags build releases (section 15).
- **Eval / web flasher:** not wired yet.

## 12. Milestones

| Milestone | Scope | Status |
|---|---|---|
| M0 | IDF project, FORIOT pins, camera, SD | **Done** |
| M1 | Recorder, eviction, REST frame/status/recordings/clips | **Done** |
| M2 | Improv, SoftAP, mDNS, `cambot` companion, web flasher | Improv serial, setup code and setup page, mDNS and the shared masked live frame done and checked on hardware; the companion finds the camera by mDNS and shows masked live view. First-run setup, the BOOT password reset, history and the Timeline are in the companion; only the BOOT reset has been tried on a camera from start to finish. Bluetooth, SoftAP and the web flasher are planned. What is done per requirement: `mvp-requirements.md`, section 12 |
| M3 | Motion, on-device GPT + JEV, nouls, registrar live UI | **Done** |
| M4a | MCP on camera; registrar ask + SQLite history | **Done** |
| M4b | On-board `/ask`, marks, richer index/events HTTP | Planned |
| M5 | OTA updates, encrypted builds, second BSP | Partition layout and rollback done; rest planned |
| M6a | Face masking on egress: every frame that leaves the device (section 14) | **In the default build**; checked on hardware, ESPDet-Pico 416 by default (section 14.7) |
| M6b | Face masking at rest: deferred rewrite of card segments (section 14.5) | Planned |
| M7 | Inference from outside the camera: annotation log, two-way sync, MCP write tools (section 16). Record-format preparation is in the MVP (16.6) | Post-MVP |
| Later | Embeddings, multi-camera hub | Planned |

## 13. Contributor rules (`AGENTS.md` summary)

- Never commit secrets. `firmware/main/secrets.h`, `.env`, API key files and
  `fixr/run/` stay gitignored.
- Prefer environment variables or hidden prompts for Wi-Fi password, camera
  password and model keys. Never print them.
- Recording comes before everything else. A change that blocks the recorder
  task is rejected.
- Printable kit changes go through the generators, exports and
  `manifest.json` together.
- Ask before formatting an SD card, erasing flash or rotating a token.
- Do not invent `cambot` commands. The companion app (`companion/`) has only
  what its README lists; for setup, follow `fixr/SETUP.md`.
- Every image that leaves the device goes through `cambot_privacy_filter()`
  (section 14), and a frame that cannot be checked is not sent.

## 14. Privacy: face masking on the device

Cambot watches benches and machines, not people. On an Opentrons OT-2 bench it
still sees people incidentally: a gloved hand loading a plate, a face leaning
in to read a label, someone walking past behind the deck. The licence moves to
one that bans surveillance of people, so faces are masked on the camera before
a frame leaves it. This is detection only. The firmware stores no identity, no
embedding and no face box beyond a per-frame count; recognition stays a
non-goal (section 1).

Two stages. **M6a (egress)** masks every frame that leaves the device and leaves
the card copy as recorded. **M6b (at rest)** masks the card copy too, later and
off the recording path. M6a is in the default build
(`firmware/components/privacy`); M6b is design only.

Sections 14.1 to 14.3 were written before the hardware tests and use the fast
detector. The default is now the accurate one, which is slower. Section 14.7
has what was measured and takes precedence.

### 14.1 Feasibility on the ESP32-S3

Detector candidates come from Espressif's `human_face_detect` 0.5.3 on esp-dl
3.3.16 (the esp-dl 3.x successor of the esp-who face models). Timings marked
*published* are Espressif's figures for the S3 at 240 MHz with 80 MHz octal
PSRAM and `-O2`, one task, nothing else running. Timings marked *estimate* are
derived from those. Sizes marked *measured* come from `idf.py size` on the
prototype branch.

| Detector (S3) | Model input | Latency | Model flash | Accuracy (mAP50-95, Espressif val) |
|---|---|---|---|---|
| MSR + MNP s8 v1 (`face_model` `fast`) | 160×120, then 48×48 per candidate | 36.5 ms + 6.6 ms per candidate, about 45–60 ms (*published*) | 187 KB (*measured* 191.5 KB rodata) | 0.367 |
| ESPDet-Pico 224 | 224×224 | 137 ms (*published*) | 469 KB | 0.504 |
| ESPDet-Pico 416 (`accurate`, the default) | 416×416 | 445 ms (*published*) | 488 KB | 0.598 |

The detector resizes whatever it is given to its own input, so its latency
hardly depends on whether the frame is QVGA or VGA. The frame size matters for
the JPEG work around it (esp_new_jpeg 1.0.2, *published* S3 rates):

| Step | QVGA 320×240 | VGA 640×480 |
|---|---|---|
| Decode JPEG to RGB | about 14 ms (*estimate*, quarter of VGA) | 49–56 ms (*published*, 4:2:0 / 4:2:2) |
| Detect, MSR+MNP | 45–60 ms | 45–60 ms |
| Mask boxes in RGB | under 1 ms | 1–2 ms |
| Encode RGB888 to JPEG 4:2:0 | about 30 ms (*estimate*) | 78–120 ms (*published*, with / without the helper task) |
| **Frame with no face** (decode + detect, original bytes sent) | **about 60–75 ms** | **about 95–115 ms** |
| **Frame with faces** (+ mask + re-encode) | **about 90–105 ms** | **about 175–235 ms** |

Expect 1.5 to 2 times those numbers on the camera, where Wi-Fi, TLS, the
indexer and the recorder share both cores and the PSRAM bus.

Cost alongside the recorder, indexer and TLS (VGA, MSR+MNP, esp-dl operator
stripping on):

| Resource | Default build | Privacy build | Notes |
|---|---|---|---|
| App image | 1,285,413 B | 2,191,913 B (+906 KB) (*measured*) | esp-dl 558 KB code, model 191.5 KB, esp_new_jpeg 91 KB, `privacy` 3.5 KB. Without `CONFIG_ESPDL_COMPILE_STRIP` the image is 2.89 MB. |
| App partition | 1.5 MB `single_app_large`, 16% free | 6 MB OTA slot in `partitions.csv`, 65% free | The masking image does not fit 1.5 MB. The two-slot table moves NVS and the app, so the first flash with it needs a full erase. |
| Static internal RAM (DIRAM) | 150,331 B used, 191,429 B free | 165,699 B used, 176,061 B free (+15.4 KB) (*measured*) | esp-dl and esp_new_jpeg globals and fast paths. This is the RAM the SD DMA and TLS fight over (section 3), so check `internal_block` on hardware. |
| PSRAM per frame | — | input copy (up to 120 KB) + 900 KB RGB888 VGA, + up to 450 KB encoder output when masking, trimmed to the JPEG size after encode (*from code*) | Peak about 1.5 MB while a frame is masked. Freed after each frame. |
| PSRAM for the model | — | not yet measured | Reported as `load_psram` and `load_internal` in `/api/v1/status` after boot. |
| Worker stack | — | 16 KB, in PSRAM | `FREERTOS_TASK_CREATE_ALLOW_EXT_MEM` is on for the S3. The worker never writes flash. |

**Verdict.** MSR+MNP fits: about 0.1 s per clear VGA frame and about 0.2 s per
masked one, about 0.9 MB more flash, 15 KB more internal RAM, and a transient
1.5 MB of PSRAM. That is fine for the live frame, MCP frame tools, indexer
keyframes and the one-a-minute thumbnail. It is too slow to mask every frame
at 5 fps as it is recorded (section 14.5). Its weak point is small faces: MSR
sees a VGA frame at 160×120, so a face under roughly 60–80 px across in VGA
(a passer-by a few metres behind the bench) is likely missed. ESPDet-Pico 224
is the fallback if hardware tests show that, at about three times the latency.

### 14.2 Stage 1, M6a: mask on egress

Every outbound JPEG goes through one call:

```c
esp_err_t cambot_privacy_filter(const uint8_t *jpeg, size_t len, cambot_privacy_frame_t *out);
void cambot_privacy_done(cambot_privacy_frame_t *frame);
```

`ESP_OK` means send `out->jpeg` and `out->len`. They point at the caller's own
bytes when no face was found, so clear frames are not re-encoded. Any other
result means send nothing.

| Egress point | Where | Hook |
|---|---|---|
| `GET /api/v1/frame.jpg` (cached and live) | `main/bringup.c` | Recorder frame: `cambot_privacy_httpd_send_live()`, one masked copy shared by every viewer, reused for up to 1 s (P-5, section 14.7). Sensor fallback when the recorder is off: `cambot_privacy_httpd_send_jpeg()`, which copies the frame and releases `camera_lock` before masking. |
| `GET /api/v1/frame/{t}.jpg` | `recorder_http.c` | `cambot_privacy_httpd_send_jpeg()` |
| `GET /api/v1/clip.mjpg` | `recorder_http.c` | `cambot_privacy_httpd_send_chunk()` per frame. A frame that cannot be checked is skipped. |
| MCP `get_live_frame`, `inspect_window` | `recorder_http.c` | `cambot_privacy_filter()` before base64. The live fallback copies out of the frame buffer first. |
| GPT caption and JEV scoring | `indexer.c` `flush_batch` | One filter per keyframe, in the indexer task. Both model calls use the masked bytes. |
| Noul example JPEGs sent to JEV with every keyframe | `recorder_http.c` | Masked once at upload (`PUT`) and stored masked. `GET` filters again for examples stored before this change. |
| Cloud relay (`req` → handlers) | `components/cloud` (other branch) | Covered once the relay calls the shared handler cores, if the filter sits in the sink's JPEG writer (section 14.4). |
| Thumbnail push, `PUT /device/v1/thumbnail` | `components/cloud` (other branch) | Must call `cambot_privacy_filter()`. |

**Fail closed.** The outcome is reported in an `X-Cambot-Privacy` response
header and counted in `/api/v1/status`:

| Outcome | When | What is sent |
|---|---|---|
| `clear` | Detector ran and found no face | Original bytes |
| `masked` | 1 to 8 faces | Each box grown by 30% per side (half again upward for hair), replaced by a mosaic at most 4 cells across, then re-encoded at quality 80 |
| `whole` | Detector not loaded, failed, or more than 8 faces | Whole frame as a 32 px mosaic, re-encoded |
| `dropped` | Frame unreadable, out of memory, or no answer within 4 s | Nothing. HTTP 503, an MCP error, a skipped clip frame, or no model call. |

There is no path that sends a frame clear because of an error. The one way a
face still leaves the device is a detector miss: a frame the model scored
`clear`. The score threshold is set to 0.35 rather than the model default of
0.5 for that reason (`CONFIG_CAMBOT_PRIVACY_SCORE_PCT`).

**Recorder first.** Detection and re-encoding run in a `privacy` task pinned to
core 1 at priority 2, below the recorder (4) and the indexer (3), so the
recorder preempts it. Callers hand it a copy and wait on a semaphore with a
timeout. A caller that gives up drops the frame and the worker frees the job
later, so a slow mask never holds the caller's buffer. No caller holds
`camera_lock` or the preview lock while it waits, and the recorder never calls
the filter. The model loads in the worker at boot (`lazy_load=false`) and only
if 2 MB of PSRAM is free, because an allocation failure inside esp-dl aborts
(C++ exceptions are off).

**Status.** `GET /api/v1/status` gains a `privacy` object (the numbers show the
shape only; none are measured):

```json
{"enabled":true,"stage":"egress","detector":"ready","model":"msr_s8_v1+mnp_s8_v1",
 "frames":120,"clear":97,"masked":18,"whole":2,"dropped":3,"timeouts":1,
 "last_faces":1,"last_ms":186,"avg_ms":131,"max_ms":402,
 "load_ms":350,"load_internal":4096,"load_psram":300000}
```

With the flag off it is `{"enabled":false}` and frames pass unchanged.

**Build flag.** `CONFIG_CAMBOT_PRIVACY` and
`CONFIG_CAMBOT_PRIVACY_FACE_DETECT` are on in `sdkconfig.defaults`, together
with esp-dl operator stripping and the face model in flash rodata, so a plain
`idf.py build` includes masking. The component manager fetches esp-dl,
`human_face_detect` and `esp_new_jpeg` only while these flags are on.

`CAMBOT_PRIVACY` without `FACE_DETECT` is a valid, smaller build: no detector,
so every outbound frame is masked whole. It suits deployments where nobody
needs a sharp remote view.

### 14.3 Throughput per path

| Path | Rate | Effect |
|---|---|---|
| Live frame, MCP frame tools | On request | Adds about 0.1–0.2 s, plus the load factor |
| Indexer keyframes | A few per minute, within the daily budget | Negligible next to the model call |
| Thumbnail push | 1 per minute | Negligible |
| `clip.mjpg` and relayed clips | 5 fps recorded | Masking at about 4–10 fps best case, so replay runs at or below real time. Next step: detect on every third frame and hold the padded boxes over the frames between. |

### 14.4 Rebase onto the handler refactor and the cloud relay

The concurrent refactor splits each handler into a core that writes to a
`cambot_sink_t`, shared by the LAN server and the relay
(`../cambot_platform/docs/firmware-integration.md` §3.3). After the rebase:

1. Put `cambot_privacy_filter()` inside the sink's JPEG writer, the one place
   every handler core sends image bytes through. That covers LAN, relay and
   any later sink with a single call, and lets the per-handler hooks in
   `recorder_http.c` and `bringup.c` go back to plain sink writes.
2. Remove `cambot_privacy_httpd_send_jpeg()` and `_send_chunk()`; they are the
   LAN-only stand-in for step 1.
3. Keep the indexer's call. Model requests do not go through sinks.
4. The thumbnail push in `components/cloud` calls the filter itself.

### 14.5 Stage 2, M6b: mask at rest

Masking before the card write means a card pulled from the camera holds no
clear face. The trade-off is CPU time on the recording path:

| Option | Privacy on the card | Recording | Verdict |
|---|---|---|---|
| Mask every frame in the recorder before the write | Full | 5 fps needs 0.5–1.2 s of masking per second of video, more than one core. The recorder would wait. | Rejected: breaks "recording comes first". |
| Queue frames to a masking writer, drop when it falls behind | Full | Loses frames whenever more than about one face frame in two arrives | Rejected: recording loss is the failure the design exists to prevent. |
| Queue frames, write clear when it falls behind | Partial, silently | Kept | Rejected: no guarantee, and the card does not say which frames are clear. |
| **Deferred rewrite:** record clear as today; a low-priority task detects on keyframes and on 1–2 fps of each closed segment, writes a box sidecar, then rewrites the segment with masked frames and swaps it in. Combine with card encryption (M5) so the clear window is not readable off the card. | Full after a lag of minutes; encrypted before | Untouched | **Recommended** |
| Record at QVGA so masking keeps up | Full | Lower resolution for everyone | Only if a deployment asks for it |

The deferred rewrite reuses the egress worker and its box sidecar also serves
`clip.mjpg` and `frame/{t}.jpg` without detecting again. It must yield to the
recorder and to eviction, pause when the card is busy, and never rewrite the
open segment.

### 14.6 Lab footage and known gaps

- Gloved hands, arms and lab coats are not faces and are not masked. That is
  intended: they are the work the camera watches.
- Faces under about 60–80 px across in VGA, profiles, faces partly behind a
  pipette or the OT-2 door, and faces under goggles and masks are the likely
  misses. Measure recall on bench footage before relying on M6a.
- A crowd (more than 8 faces) masks the whole frame.
- The 32 px whole-frame mosaic keeps the bench layout readable but not labels
  or screens.

### 14.7 Measured on hardware (December 2026)

Checked on the dev board (OV3660, 8 MB PSRAM, 640×480) with
recording, Wi-Fi and the registrar live view running.

- **Default detector is now ESPDet-Pico 416** (setting `face_model`, values
  `accurate` and `fast`; MSR+MNP stays built in). The fast model missed about
  a quarter of frames in an informal test, mostly profiles, glasses and faces
  far away; the 416 model masked those. Search time is about 0.9–1.0 s per
  frame with no face and about 1.5 s with a face masked, against 150–165 ms for
  MSR+MNP. `CAMBOT_PRIVACY_TIMEOUT_MS` is 4000 so queued callers are not
  dropped.
- **esp-dl memory.** esp-dl allocates parameters and tensors through
  `dl::tool::malloc_aligned()` and `calloc_aligned()` with
  `MALLOC_CAP_DEFAULT`, which the S3 allocator serves from internal RAM first.
  The 416 model then used up internal RAM, SD DMA and Wi-Fi failed, and the
  firmware aborted. The privacy component wraps both functions at link time
  (`espdl_alloc.c`, `-Wl,--wrap`) so requests that do not name internal or DMA
  memory go to PSRAM first. The managed component is not modified. Plain
  `malloc` calls during the load are also routed to PSRAM with
  `heap_caps_malloc_extmem_enable()`.
- **Load at boot only.** Loading a model while the recorder and Wi-Fi are busy
  can still briefly use up internal RAM and abort the firmware, so
  `face_model` applies at the next restart; there is no live switch.
- **Unchanged frames skip the search** (`scene.c`, Kconfig
  `CAMBOT_PRIVACY_SKIP_UNCHANGED`, `CELL_DIFF` 12, `RECHECK_MS` 10000).
- **Masking can be turned off** at runtime (`face_mask`, `POST
  /api/v1/privacy`); frames then pass unchanged with `X-Cambot-Privacy: off`.
  The model stays loaded so turning it back on is immediate.

- **Shared masked live frame (P-5).** `frame.jpg` no longer masks once per
  request. `privacy/live_frame.c` (ESP-IDF-free, host test
  `test/host/c/test_live_frame.c`) keeps one masked copy keyed by the
  recorder's frame sequence. A request for the cached frame is a *hit*; a
  request that arrives while a search runs *joins* it and gets the same bytes
  and `X-Cambot-Privacy`; otherwise it *fills* (starts the one search). The
  HTTP server runs its handlers on one task, so a search there would block
  every other request and each queued request would search a newer frame.
  `privacy_live.c` therefore hands fills and joins to a "live" task with
  `httpd_req_async_handler_begin()`; hits and `face_mask` off are answered on
  the HTTP task. Fail closed: a failed or timed-out search clears the cache,
  and its joiners get 503 `X-Cambot-Privacy: dropped`. A frame sent unchanged
  because masking was off is never cached. Responses carry `X-Cambot-Live`
  (`hit`, `join`, `fill`, `off`) and `X-Cambot-Frame` (sequence);
  `GET /api/v1/privacy` reports `live` counters, and the log prints
  `live=stats` every 50 requests.
- **Slow requests come first.** Recorded frames, clips, the noul test and MCP
  run one at a time on the `httpwork` task. While one runs, `frame.jpg`
  starts no face search and answers 503 with `X-Cambot-Live: paused` and
  `Retry-After: 1`. The rule is in `httpwork/busy.c` (host test
  `test/host/test_busy.py`). Not yet checked on a camera.
- **P-5 measured** on the dev board (OV3660, accurate model, empty desk, SD
  recording, a registrar polling about 3 frames a minute in the background).
  Two-minute phases; "searches" are filter calls from live view, "detector"
  the searches that ran the model rather than the unchanged-frame skip.

  | Load | Requests/min | Searches/min | Detector/min | Recorded frames/min |
  |---|---|---|---|---|
  | Idle | 3 | 1.5 | 1.0 | 198–200 |
  | 1 loop, back to back | 108 | 104 | 7.0 | 193–197 |
  | 3 loops, back to back | 143 | 48 | 5.3 | 192–194 |
  | 1 loop, 2 s between requests | 18 | 16.5 | 5.0 | 197–199 |
  | 3 loops, 2 s between requests | 46 | 30 | 6.9 | 197 |

  Back to back, three loops cost fewer searches than one: each search served
  about three requests (94 joins a minute), at 1.26 s per request against
  0.57 s for one loop. The recorder lost 1–3% of its frames under either
  back-to-back load and none measurable at a 2 s poll; no request failed,
  timed out or was dropped. At a 2 s poll the viewers' requests overlap less,
  so three viewers cost 1.8 times the searches of one: the cache merges only
  requests that arrive during a search or for the same recorder frame, and
  the recorder makes a new frame every 0.3 s. So the cache now also has a
  reuse window: a masked frame stored less than 1 s ago (`LIVE_REUSE_MS` in
  `privacy_live.c`) is a *hit* even when the recorder has a newer frame.
  That caps live view at one search a second for any number of viewers, at
  the price of a picture up to 1 s older, which a 2 s poll does not show.
  Every frame served is still masked, and a failed search still empties the
  cache. The recorder ran at about 3.3 frames a second, not
  5, with or without viewers. Internal RAM free during the runs: 75–77 KB
  (lowest 66.6 KB), largest block 31.7 KB.
- **mDNS (S-9).** `main/mdns_service.c` with the `espressif/mdns` component
  (1.15.1) answers at `cambot-XXXX.local` and advertises `_cambot._tcp` on
  port 80 with TXT `id`, `fw` and `configured` (`1` when an admin password
  is set). `dns-sd -B _cambot._tcp` lists the camera and `dns-sd -L` shows the
  three keys. The station also gets an IPv6 link-local address: without one
  the camera cannot answer AAAA queries, and curl on macOS waited 5.3 s for
  that answer before each new connection to the `.local` name (0.08–0.3 s
  with it). Cost: image 2,806,577 to 2,852,937 bytes (45% of the 6 MB slot),
  static internal RAM 175,731 to 178,243 bytes, plus the mDNS task's 4 KB
  stack in internal RAM.
- **Send buffer** (`CONFIG_LWIP_TCP_SND_BUF_DEFAULT` 23040, was the default
  5760). Outside masking, most of a clip's time was the Wi-Fi send: a VGA
  picture is about 21 KB, so each one waited several times for the viewer to
  confirm, and a lost packet stalled the clip for about 1.5 s. Holding a whole
  picture took a clip with masking off from 0.16–0.19 to 0.055 s a picture.
  In a timing build that raised it for the clip connection only, a busy masked
  clip went from 1.59 to 1.15 s a picture; the face search is the rest. The
  buffers go to PSRAM first. Under six live viewers, or a clip with four
  status pollers, the lowest free internal RAM was 39 KB, against 38 KB with
  the default buffer.

Still to check: recall on OT-2 bench footage, the fail-closed paths
(corrupt JPEG, short timeout), a long `clip.mjpg` under masking, how often
the unchanged-frame skip fires in an empty lab, and live view with a face in
the scene, where every search runs the detector (about 1.5 s).

## 15. Releases (R-3)

A tag builds a release. `.github/workflows/release.yml` runs when a tag
matching `v*` is pushed. It accepts `vMAJOR.MINOR.PATCH` with an optional
suffix (`v0.1.0`, `v0.1.0-rc.1`) of at most 31 characters, the size of the
version field in the app image; any other tag fails the run.

**Build.** The same container (`espressif/idf:v5.5.6`) and command as the
`release` job in `ci.yml`: `sdkconfig.defaults`, no `secrets.h` (the run
fails if one exists), so the camera boots unconfigured. Then
`tools/check_app_size.py`.

**Version.** Before building, the workflow writes the tag to
`firmware/version.txt`. ESP-IDF reads that file in place of `git describe`,
so `esp_app_get_description()->version`, the `fw` mDNS key, `/ping` and Improv
report the bare tag, never a commit hash or `-dirty`. `version.txt` is not
committed; without it, local builds keep reporting `git describe`.
`tools/package_release.py` reads the version back out of the app image and
fails if it differs from the tag.

**Files.** `tools/package_release.py BUILD_DIR --version TAG --out DIR`
writes these, with no version in the names, so
`https://github.com/A3Analytics/gizmonic-cambot/releases/latest/download/<name>`
keeps working from one release to the next:

| File | What it is |
|---|---|
| `cambot-esp32s3-merged.bin` | Bootloader, partition table, OTA data and app in one image (`esptool merge_bin`). Flash at `0x0`. **Erases the settings.** |
| `cambot-esp32s3-bootloader.bin` | Bootloader, `0x0` |
| `cambot-esp32s3-partition-table.bin` | Partition table, `0x8000` |
| `cambot-esp32s3-ota-data-initial.bin` | OTA data, `0x19000`: boots `ota_0` |
| `cambot-esp32s3-app.bin` | App, `0x20000` (`ota_0`) |
| `flash_args` | Flash mode, frequency, size and the offsets above, for `esptool write_flash @flash_args` |
| `manifest.json` | ESP Web Tools manifest for the browser flasher (L-1): chip family `ESP32-S3`, the four separate images by relative path and offset, and `new_install_prompt_erase` so a first install can start from erased flash |
| `LICENSE.txt` | Cambot's license, Apache-2.0 |
| `THIRD_PARTY_NOTICES.txt` | Licenses of the libraries in the images, written from the linker map by `firmware/tools/third_party_notices.py`. CI fails on a library whose license is not known |
| `SHA256SUMS` | SHA-256 of every file above, `sha256sum -c` format |

The offsets come from the build's `flasher_args.json`, so they follow
`partitions.csv` if it changes.

**Settings.** NVS (`0x9000` to `0x18fff`) lies between the partition table and
the OTA data, and the merged image fills that gap with `0xFF`. Flashing it
therefore erases the camera's Wi-Fi, password, tokens and settings. It is for a
first install. The separate images skip NVS, so `flash_args` and the manifest
keep the settings on an update; `package_release.py` fails if one of them would
reach NVS. The setup page asks, and blanks NVS itself when the user wants a
clean start. Flash past the end of the app is left alone either way.

**Release.** A second job checks `SHA256SUMS`, then creates a **draft**
GitHub Release for the tag with the files attached and notes that give the
esptool commands. Tags with a suffix are marked pre-release. Re-running the
workflow replaces the files of a draft and refuses to touch a published
release. A person reviews the draft and publishes it; until then the files
are not public and `releases/latest` still points at the previous release.

**Cutting a release.**

```bash
git tag -a v0.1.0 -m "Cambot firmware v0.1.0"
git push origin v0.1.0
```

What to check before publishing the draft is in
[`release-checklist.md`](release-checklist.md).

**Flashing a release with esptool only (L-3).** This erases the settings:

```bash
python -m pip install esptool
curl -LO https://github.com/A3Analytics/gizmonic-cambot/releases/latest/download/cambot-esp32s3-merged.bin
curl -LO https://github.com/A3Analytics/gizmonic-cambot/releases/latest/download/SHA256SUMS
shasum -a 256 -c --ignore-missing SHA256SUMS
python -m esptool --chip esp32s3 --baud 115200 write_flash 0x0 cambot-esp32s3-merged.bin
```

**Web flasher note.** GitHub release downloads do not send CORS headers, so
a page on another origin cannot fetch them directly. The setup page (L-1)
serves `manifest.json` and the images it names from its own origin, side by
side; the relative paths in the manifest need no change. The publish workflow
puts them, with `SHA256SUMS` and the two license files, in the `cambot` package. Checked
locally on a build of this tree: the merged image holds each part
byte-for-byte at its offset, and `esptool image_info` reads the tag as the
app version. Both ways of flashing v0.1.0 were tried on a board: the merged
image starts as a new camera, and the separate images keep the settings.

## 16. Inference from outside the camera (post-MVP)

Requirements I-5 to I-8 in `mvp-requirements.md`. The MVP ships only the
preparation in 16.6; the rest is milestone M7.

### 16.1 Why

Indexing on the camera needs a model key on the camera and spends that key on
every keyframe. Many owners would rather run no inference on the camera and
use the agent they already have (Cursor, Claude Code, a script) when they need
an answer, or run all inference on a remote machine in batch. The camera keeps
recording, choosing keyframes by motion and masking every frame that leaves
it. Agents fetch the frames, run their own models, and write the results back
so every client sees them.

### 16.2 Keyframe records (MVP, I-5 and I-6)

The camera writes one record per keyframe, whatever the indexing state. A
record with no model output:

```json
{"t":"2026-12-14T15:02:11.000Z","seg":"2026-12-14T15-02-00Z","frame":341,
 "motion":0.042,"source":"camera","skip":"off"}
```

With captions and noul scores:

```json
{"t":"…","seg":"…","frame":341,"motion":0.042,"source":"camera",
 "caption":"…","objects":[…],"actions":[…],"robot_state":"…",
 "model":"openai/gpt-4.1-mini",
 "watch":{"tip_attached":0.91},"boxes":[…],"watch_model":"typesafe/…",
 "verified":false}
```

Rules:

- A field no model produced is left out, never written as `""` or `[]`.
- `model` appears only with `caption`; `watch_model` only with `watch`.
- `skip` appears only when no model ran for that record: `off` (indexing
  switched off), `no_key`, `budget` (I-4), `schedule` (I-3) or `error` (a
  model call failed; the last error is on Health). If captions ran and JEV
  did not, there is no `skip`; the missing `watch` says so.
- `seg`, `frame` and `t` together identify the keyframe. `seg` plus `frame` is
  not enough: after a restart within the minute the recorder drops frames whose
  data was lost and reuses their numbers (section 4). `t` stays unique per
  camera (the companion's key).
- Readers treat a missing field as "not produced". Old records with empty
  strings still load.

### 16.3 Annotations (M7)

Any inference result from anyone other than the camera's own indexer is an
annotation, stored apart from the keyframe record:

| Field | Meaning |
|---|---|
| `id` | ULID made by the writer. Unique across cameras and writers |
| `target` | `{"t": …, "seg": …, "frame": …}` for a keyframe, or `{"from": …, "to": …}` for a time range |
| `kind` | `caption`, `noul`, `boxes`, `tags`, `note`, … |
| `source` | `camera`, `companion`, or the name of the token that wrote it |
| `model` | Model that produced it, free text |
| `body` | JSON, at most 4 KB |
| `created_at` | Writer's time, for display only |
| `supersedes` | Optional `id` this replaces |
| `deleted` | Optional `true`: a tombstone for `supersedes` |

Annotations are never edited. A correction is a new annotation that
`supersedes` the old one; a deletion is a tombstone. The current view of a
keyframe is the newest annotation of each kind that nothing supersedes.
Merging two copies is a union by `id`, so writers never conflict and sending
the same annotation twice is harmless.

The camera's own captions can stay in the keyframe record; readers show them
as annotations with `source: camera`.

### 16.4 Storage and sync (M7)

On the card, `annot/YYYY-MM-DD.jsonl`, appended in the order the camera
accepts them. The camera gives each accepted annotation a sequence number
`seq` that only rises (the last value is kept in NVS).
Annotations are small and are kept after their video is evicted, so old
answers stay searchable though their frames are gone.

| Route / tool | What it does |
|---|---|
| `GET /api/v1/annotations?since_seq=N&limit=…` | Annotations accepted after `N`, oldest first, with `next_seq`. Catches a late annotation on an old keyframe, which a time cursor misses |
| `POST /api/v1/annotations` | A batch of up to 50. Returns the `seq` given to each. A repeated `id` returns its existing `seq` if the camera can find it cheaply; otherwise it is stored again and readers drop repeats by `id` |
| MCP `list_keyframes` | Keyframes in a range, optionally only those without a given `kind` (the to-do list for an agent) |
| MCP `get_frame` | The masked JPEG for a keyframe (`seg`, `frame`, `t`). Every frame still goes through the egress mask (F-1, section 14) |
| MCP `write_annotations` | Same as the POST route |
| `search_index`, `read_index_page` | Include current annotations next to each keyframe |

Writing needs a token with the `annotations:write` permission. Rate and size
limits protect the card and the recorder: a cap on annotations per minute
and the 4 KB body limit, answered with `429` and `413`.

**Companion.** The SQLite cache (A-12) gains:

```sql
keyframes(camera_id, t, seg, frame, motion, line, PRIMARY KEY(camera_id, t))
annotations(id PRIMARY KEY, camera_id, t, seg, frame, kind, source, model,
            body, created_at, supersedes, deleted,
            camera_seq)               -- NULL until the camera accepts it
sync_state(camera_id, keyframe_cursor, annot_seq)
annotations_fts USING fts5(body)      -- local search
```

Each sync pushes the outbox (annotations with `camera_seq IS NULL`), then
pulls everything after `annot_seq`. The companion exposes the same MCP tools,
so an agent can write while the camera is offline; both paths end in the same
state because annotations merge by `id`.

### 16.5 Trust and webhooks (M7, I-8)

- The timeline, search and chat show `source` and `model` on every
  annotation, so camera results and agent results are never confused.
- Noul webhooks fire on the camera's own scores only, by default. A camera
  setting extends them to annotations from tokens the owner marks as trusted,
  for a remote machine that runs all inference in batch. When enabled, the
  webhook payload carries the keyframe time and the annotation's `created_at`
  so receivers can tell a late result from a live one.
- Annotations never change settings, nouls or webhooks.

### 16.6 MVP preparation task (firmware, needs a camera)

To be done by the firmware track when a camera is on the bench (week 3 in
`mvp-requirements.md` section 8). It changes the record format only; no new
routes.

1. In `cambot_indexer_submit` (`indexer.c`), stop returning early when
   captions and JEV are both off. Queue a light item with no JPEG copy, and
   have the indexer task write a record with `skip: off`. Do the same, with
   the right `skip`, when the budget is spent, when no key is set, and when a
   model call fails.
2. In `write_record`, follow 16.2: leave out caption fields when there is no
   caption, set `model` only with a caption, add `watch_model`, `source` and
   `skip`.
3. Keep `GET /api/v1/index/latest` returning the newest record; the registrar
   caption card shows the newest record that has a caption.
4. Update the host contract (`host/cambot_index`), the companion tests' fake
   camera (`test/companion/fake_history_camera.py`), the LAN simulator data
   once it exists (T-4) and the host C tests; add a fixture with no model
   output for T-9.
5. Companion (`companion/src/cambot/history.py`, `sync.py`): records without
   `caption` already load (empty caption). Two changes: while captions and
   nouls are both off the sync looks for new records only every 10 minutes, so
   motion-only records would show up late; look as often as with indexing on.
   And the cache sets `PRAGMA user_version` but never reads it, so on an older
   version delete `history.sqlite` and sync again (A-12).
6. On the camera, with indexing off: records appear about every 60 s idle and
   every 3 s with motion; recording frame rate and the internal RAM floor do
   not move (T-6); `read_index_page` returns them; the companion timeline shows
   them by motion. Then turn captions on and check a captioned record.
