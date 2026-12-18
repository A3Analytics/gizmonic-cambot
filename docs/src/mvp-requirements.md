---
title: "Gizmonic Cambot: MVP requirements"
subtitle: "A camera a grad student can set up alone, for SLAS 2027 and the lab pilots"
author: "Gizmonic Cambot project · CC BY 4.0"
date: "Draft 2 · December 2026"
---

<div class="note">
<strong>Status.</strong> Draft for review. This document sets the scope for
the first public release. It changes the architecture in
<code>firmware-repo-plan.md</code>: the camera records, indexes and masks on
its own, and people use it through <code>cambot</code>, a companion app
installed with pip that replaces the LAN registrar. The camera no longer
registers itself; the app finds it. Sections 1 to 11 say what the release needs.
<strong>Section 12 says what is built and what has been tested on a
camera.</strong> Items marked <strong>TBV</strong> are not verified on hardware yet.
</div>

<div class="note">
<strong>Changed in draft 2.</strong> Draft 1 put the admin page, live view and
chat on the camera. Live view is an absolute requirement for SLAS, and
building all of that into the firmware put it at the end of a long chain. Draft
2 moves the UI into the companion app, so it is built in parallel with the
setup work and needs no flash or RAM on the camera. Serving the same UI from
the camera stays a stretch goal (A-14).
</div>

## 1. Goal

Put working cameras in front of real lab users and learn whether they find
something useful with them. Two audiences:

- **SLAS 2027 (late January).** Visitors see a live camera answer questions
  about a running instrument, and leave with a link to the repo and the docs.
- **Pilot labs (January to March).** About 5 to 10 labs each get 1 to 3
  cameras, either pre-flashed by us or built from the repo.

**The bar for every requirement:** a grad student with a laptop, no embedded
experience and no help from us gets from "box on the bench" to "the camera
answered my first question" in **under 15 minutes** for a pre-flashed unit,
and in **under 1 hour plus print time** for a self-built one. Both times
include installing the companion app.

We assume pilot users can install a Python package from a terminal. The
install must still be one command that works on a clean laptop (A-1).

**Not goals for the MVP:** a hosted service, multi-user accounts, remote access
from outside the LAN, enterprise Wi-Fi such as eduroam (labs use a device or IoT network; see 4.1), audio, cloud video storage,
face recognition, the setup chat, the cost estimate, firmware updates over Wi-Fi, the setup page on a public website (all planned right after the MVP), and an admin page served by the camera (stretch goal A-14).

## 2. Recommended architecture

**The camera works alone. People use it through `cambot`, a companion app on
their laptop.**

The camera records, indexes with a vision model, masks faces on everything it
sends out, and serves REST and MCP. It needs no computer to keep doing that.
The companion is how a person sees and changes it: live view, setup, nouls,
history and chat.

| Piece | Runs on | Job |
|---|---|---|
| Firmware | Camera | Record, index, face-mask outbound frames, serve the REST API and the MCP endpoint, advertise itself over mDNS |
| `cambot` companion | User's laptop (Python, `pipx install` or `uvx`) | Find cameras, first-run setup, live view, Scene page and nouls, settings, health, index history, chat |
| Companion UI | Static HTML and JS, served by the companion on `localhost` and run in the browser | Every screen. It calls only the camera API, through the companion, so the camera can serve the same files later (A-14) |
| Chat agent loop | Companion | Holds the conversation, calls the camera's MCP tools, calls the model provider directly |
| Setup page | The companion, on `localhost`. After the MVP also a public website over HTTPS (S-12) | Browser flasher and Bluetooth Wi-Fi setup. One static page (S-11). Holds no data |
| Cambot Cloud | Hosted, optional | Remote access through the existing relay. Not in the open-source MVP path |

Why this split:

- **Live view does not wait for the firmware.** The UI is built against the
  LAN simulator (T-4) while the firmware track does setup, the API and masking.
- **No flash, RAM or CPU on the camera for the UI or chat.** The camera's job
  stays bounded: serve masked frames and answer short API and MCP calls. The
  earlier lesson (the camera became unreachable while it ran long asks) stays
  respected. The model proxy on the camera (draft 1, A-4) is not needed.
- **One tool surface.** The built-in chat uses the same `/mcp` tools that Claude
  Desktop, Claude Code or Cursor use. Improving a tool improves both.
- **Several cameras in one window**, and history longer than the SD card, which
  draft 1 left to a later companion.
- **The camera API becomes the contract** (T-3). Everything the UI does is a
  camera endpoint, so moving the UI onto the camera later changes where the
  files are served from, not what they do.

The cost: the user installs a Python package, and live view and chat need the
laptop to be on. Recording, indexing and masking never do.

```text
 Setup page (in the companion)    Cambot (ESP32-S3) on the lab LAN
 ┌─────────────────────────┐      ┌──────────────────────────────────┐
 │ Browser flasher (USB)   │─USB─►│ recorder → SD card (raw video)   │
 │ Wi-Fi setup (BLE / USB) │─BLE─►│ indexer  → model APIs ───────────┼─┐
 └─────────────────────────┘      │ privacy: face mask on all egress │ │
                                  │ REST, /mcp, mDNS _cambot._tcp    │ │
 Laptop on the LAN                └──────────────────────────────────┘ │
 ┌─────────────────────────┐ HTTP            ▲                         │
 │ cambot companion        │─────────────────┘                         │
 │  UI on localhost        │                                           │
 │  chat loop, history ────┼──────────────────► OpenAI · Anthropic · JEV◄┘
 └─────────────────────────┘
 Claude Desktop / Code / Cursor ─► camera /mcp
```

## 3. Setup paths

Both paths end at the same first-run setup in the companion.

### 3.1 Pre-flashed unit (from us)

1. Unbox. The SD card is in, the case is assembled, and a sticker has a QR code
   to the quick start (D-1) and the camera's name (`cambot-ab12`).
2. Plug USB-C into a 5 V supply. The LED blinks: waiting for Wi-Fi.
3. On a laptop, install and open the companion (`pipx install cambot`, then
   `cambot`; the exact command depends on Q-7) in Chrome or Edge. Click **Set up
   a new camera**, then **Connect by Bluetooth**. Pick the camera, pick the
   network, type the password.
4. The page shows the camera's IP address and MAC address, and hands the camera
   to the companion with its one-time setup code.
5. The user sets an admin password, pastes an API key, names the camera and
   confirms the time zone (filled in from the laptop). A camera that is already
   on the network can be added from the companion's list or by IP address.
6. The **Scene** page: aim the camera with the live view, describe what it
   watches (a pre-filled example shows the form), and pick or edit watch
   questions (nouls) from starter examples. **Test** scores them on the live
   frame right away.
7. Ask a first question on the **Ask** page.

### 3.2 Self-built unit (from the repo)

1. Order the parts in the README bill of materials. Print the kit.
2. Insert the SD card, assemble, connect the **TTL** USB-C port to the laptop.
3. Flash the latest release binary by one of the three paths below.
4. Continue from step 4 above.

Pre-flashed units skip this step. Every path below writes the **same release
binary** and hands over to the **same** Wi-Fi setup and first-run wizard, so
there is one thing to test and one set of docs after flashing.

**Path A: browser flasher (default).** Install and open the companion, open its
setup page in Chrome or Edge and click **Install firmware**. Nothing else is
downloaded or installed. The browser
asks which serial port to use (Web Serial), then JavaScript on the page writes
the binary (Espressif's esptool-js) and asks for Wi-Fi
over the same USB connection (Improv serial). The page follows a fixed script:
it can explain known failures but cannot adapt to an unusual machine.

**Path B: coding agent (backup, and first choice for anyone who has one).**
When the browser flasher fails, or the user prefers it, the page shows a prompt
to paste into Claude Code, Cursor or Codex. The prompt points the agent at
`fixr/SETUP.md`. The agent installs esptool with pip, downloads the release
binary, checks its checksum, finds the port, fixes driver and permission
problems, flashes, and verifies the boot. It does **not** install ESP-IDF or
compile, which removes the slowest and most fragile part of today's path. The
agent reports what it saw at each step and stops after two failed attempts, as
the setup contract requires.

**Path C: build from source (developers).** For people changing the firmware:
install ESP-IDF, build, flash, as today. Secrets no longer go into
`secrets.h`; it stays only as optional development defaults.

Known failures the browser flasher must explain, and the agent must handle:

| Failure | Usual cause | Fix |
|------------------|----------------------------------|------------------------------|
| No port in the browser list | Charge-only cable, cable in the OTG port, missing CH340 driver (older Windows, some macOS) | Other cable, TTL port, driver link |
| Port found, cannot connect | Board did not enter download mode | Hold BOOT, tap RST, release BOOT, retry |
| Permission denied (Linux) | User not in `dialout` | `sudo usermod -aG dialout $USER`, log out and in |
| Fails partway | Loose cable, unpowered hub, baud too high for the CH340 link | Direct port, retry at 115200 |
| Browser not supported | Firefox or Safari (no Web Serial) | Chrome or Edge, or Path B |

## 4. Requirements

Priorities: **P0** ships for SLAS and the pilots. **P1** ships for the pilots if
time allows, else soon after. **P2** is later.

### 4.1 Setup and provisioning (S)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| S-1 | All configuration lives in NVS, set at runtime: Wi-Fi, admin password, API keys, time zone, name, scene description, indexing settings. A build with an empty `secrets.h` boots into setup mode. | P0 |
| S-2 | Bluetooth LE Wi-Fi setup using the Improv Wi-Fi protocol, from the setup page through Web Bluetooth (Chrome and Edge on macOS, Windows and Linux; Android needs the public page, S-12). The page lists networks the camera can see. | P0 |
| S-3 | Improv over the USB serial port, in the same page right after flashing. | P0 |
| S-4 | After Wi-Fi joins, the camera returns its IP address and a one-time setup code through Improv. The page shows them with the MAC address and the mDNS name. | P0 |
| S-5 | Setup mode starts on first boot, after a factory reset, and when saved Wi-Fi fails for 5 minutes. Bluetooth turns off once the camera is set up and connected, to free memory (Wi-Fi and BLE coexistence on the S3 costs RAM, TBV how much). | P0 |
| S-6 | Factory reset: hold BOOT for 10 seconds. It erases the NVS configuration, not the SD card. The companion also has it, behind the admin password. | P0 |
| S-7 | Fallback for iPhones and browsers without Web Bluetooth: a SoftAP network `Cambot-Setup-XXXX` with a captive page for Wi-Fi only. | P1 |
| S-8 | Network assumption: labs join the camera to a 2.4 GHz WPA2 or WPA3 Personal network they are allowed to use, usually the institution's device or IoT network (the camera's MAC address registered by IT) or a lab router. Enterprise Wi-Fi (eduroam, per-person logins) is not supported, and we do not document workarounds for it. Revisit only if pilots show a common need we can meet. | P0 (doc) |
| S-9 | The camera answers at `http://cambot-XXXX.local` and advertises an mDNS service `_cambot._tcp` with its name, firmware version and whether it is set up, so the companion can list it. The camera no longer POSTs to a registrar (`/api/register` is removed from the release build). | P0 |
| S-11 | The setup page is one static bundle, served by the companion at `http://127.0.0.1` (browsers treat `localhost` as secure, so Web Serial and Web Bluetooth work there). It loads the firmware manifest and binary from its own site by a relative path, so the companion's package carries a copy. A finished Wi-Fi setup adds the camera to the companion directly with its IP address and setup code. Needs Chrome or Edge. | P0 |
| S-12 | The same bundle on a public website over HTTPS (GitHub Pages while testing, then a3analytics.ai), with its own copy of the firmware, because GitHub release downloads cannot be fetched from another site's page. After Wi-Fi it shows the install command for the companion. Not in the MVP because the page alone cannot finish a setup: live view, model keys and MCP tokens need the companion or the API. | Post-MVP |
| S-10 | The setup page warns about the common failures before the user tries: 5 GHz-only networks, guest networks with sign-in pages, and networks that block devices from seeing each other (client isolation). | P0 |

### 4.1a Flashing (L)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| L-1 | Browser flasher on the setup page (ESP Web Tools manifest from R-3), flashing at a baud the CH340 link handles reliably (115200 unless tests show more works). The page uses esptool-js directly: ESP Web Tools fixes the baud in its code and reports only general errors. | P0 |
| L-2 | The flasher detects each failure in the table in section 3.2 where it can, and shows that row's fix. After any failure it offers Path B with a ready-to-copy agent prompt. | P0 |
| L-3 | `fixr/SETUP.md` gains a release-binary path: pip install esptool, download the binary from GitHub Releases, verify the checksum, flash, check the boot line. No ESP-IDF. Building from source moves to its own section. | P0 |
| L-4 | Host profiles (`fixr/profiles/`) cover the release-binary path on macOS, Windows and Linux, so agents start with known driver and port notes. | P1 |
| L-5 | Both paths are tested on a clean macOS, Windows and Linux laptop before the freeze. | P0 |

### 4.2 Companion app (A)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| A-1 | `cambot` is a Python package (3.10 or newer) installed with one command, `pipx install cambot` or run with `uvx cambot`, and also runnable from a repo checkout. Few dependencies, all pure Python or with wheels for macOS, Windows and Linux. Tested on clean laptops (L-5). | P0 |
| A-2 | Running `cambot` starts a local web server on `127.0.0.1` and opens the browser. It does not listen on the LAN by default, because it holds the camera tokens and model keys. | P0 |
| A-3 | The UI is a static bundle (HTML, JS, CSS) shipped in the package. It talks only to the companion's `/api` routes, which forward to the camera API unchanged, plus a few companion routes (discovery, history, chat). No framework that needs a build step on the user's machine. | P0 |
| A-4 | Finding cameras: list cameras that advertise `_cambot._tcp` (S-9), and always offer **Add by IP address**. Remember added cameras, show each as online or offline, and say what to check when none is found (client isolation, a different network, mDNS blocked). | P0 |
| A-5 | First-run setup for a new camera: the setup code from S-4 (or a BOOT press on the camera within 2 minutes), then admin password, model keys, time zone and camera name. The companion receives an API token for that camera and keeps it in the OS keychain, or in a file readable only by the user when no keychain is available. | P0 |
| A-6 | **Live** view: polls the camera's masked frame about every 2 s, shows when the frame was taken, the masking badge (F-5) and a clear state when the camera stops answering. An aim grid can be turned on. Live view is never cut (section 8). | P0 |
| A-7 | Model keys for OpenAI, Anthropic and JEV, any subset. The key the camera needs for indexing is written to the camera (write-only; the API shows the last four characters). The chat key stays in the companion's keychain. Each key has a **Test** button that makes one small live call and reports the exact error (bad key, no credit, model not found, network blocked). | P0 |
| A-8 | Provider choice: captions and chat use OpenAI or Anthropic, whichever has a key; if both, the user picks. JEV powers nouls only. An OpenAI-compatible base URL setting lets labs use a local model server (Ollama, vLLM) or another provider (P1). | P0 |
| A-9 | Pages: **Cameras** (the list from A-4), **Live**, **Timeline** (keyframes, motion, captions, noul scores; scrub; clip download), **Ask** (chat), **Scene** (A-10), **Settings**, **Health**. | P0 |
| A-10 | Scene page: live view with an aim grid; a scene description field pre-filled with an example ("An Opentrons OT-2 liquid handler on a lab bench, seen from the front"); a noul editor ported from the registrar with starter nouls to copy ("Is a pipette tip attached?", "Is the deck door open?", "Is a person at the bench?"); and a **Test** button that scores the nouls on the live frame. | P0 |
| A-11 | Health: SD card present and free space, hours of video kept, Wi-Fi signal, time sync, indexing on or off, calls today against the budget, last model error, firmware version, uptime. Every red item links to its fix in the docs. Indexing off, or no model key at all, is a normal state shown in grey, not a red item (I-5). Set the camera clock from the laptop when SNTP is blocked (common on lab networks), and warn while time is unsynced. | P0 |
| A-12 | Index history: the companion syncs index records from each camera into a local SQLite file (as the registrar does today), so the timeline and chat reach further back than the camera's RAM. The SQLite file is a cache that can be rebuilt: it records a schema version (`PRAGMA user_version`, set today), and a companion that finds an older one deletes it and syncs again rather than migrating (not built yet; section 16.6 of the firmware plan). The companion treats the sync cursor as opaque and never parses it. Records without a caption or noul scores (I-5) are kept and shown on the timeline by motion. These rules keep the post-MVP annotation sync (I-7) a change of the sync code only. | P0 |
| A-13 | Download a support bundle (camera status, recent log lines, config with secrets removed, companion version). Format the SD card behind a typed confirmation. | P1 |
| A-14 | **Stretch:** the camera serves the same UI bundle, gzipped in the firmware image, for labs that cannot install the companion. Needs cookie login on the camera (X-1), a size budget (under 400 KB) and a way to run chat without the companion. Not before SLAS. | Stretch |

### 4.2a Camera API for the companion (P)

Everything the companion does goes through these. They are part of the API
spec (T-3) and are built first, so both tracks work against the same contract.

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| P-1 | Settings: read and write name, time zone, scene description, indexing settings, `face_mask`, `face_model`; nouls: list, add, edit, delete, test on the live frame. | P0 |
| P-2 | Keys: set and clear each model key; reads show only the last four characters. | P0 |
| P-3 | Setup: exchange the one-time setup code (or a recent BOOT press) for an admin password and an API token; create and revoke tokens. | P0 |
| P-4 | Health and time: one status call with every A-11 item; set the clock. | P0 |
| P-5 | Live frame: one masked JPEG per new recorder frame, cached and shared by every caller, so three open viewers cost one face search, not three. | P0 |
| P-6 | Factory reset and SD card format, each behind the admin password and a confirmation field in the request. | P1 |

### 4.3 Chat agent (C)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| C-1 | The chat runs in the companion, uses the camera's MCP tools (`get_status`, `search_index`, `read_index_page`, `inspect_window`, `make_clip`, `get_live_frame`) and the companion's index history, and calls the model provider directly with the key from A-7. | P0 |
| C-2 | Answers cite times and show the frames they relied on; clicking a time opens the timeline there. | P0 |
| C-3 | Setup chat: the agent reads the live frame and settings and **proposes** changes (scene description, nouls, indexing settings) as cards the user applies with a click. It never changes settings by itself. Post-MVP; build it if pilot users struggle to write nouls. | Post-MVP |
| C-4 | Chat history is kept by the companion, per camera. The camera stores none. | P0 |
| C-5 | Tool calls are bounded: page sizes, frame counts per answer, and a per-question cap on model calls, shown to the user. | P0 |
| C-6 | Connect an MCP client from the companion, with no terminal: the user enters the camera password and names the client; the companion makes a separate API token for it on the camera and shows it once, inside copyable config for Claude Desktop, Claude Code or Cursor and the camera's `/mcp` endpoint. The companion does not store that token or reuse its own. Revoking is X-1. | P0 |

### 4.4 Indexing and cost (I)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| I-1 | Settings: keyframe interval while active (default about 3 s) and while idle (default about 60 s), motion sensitivity, caption model, and the daily call cap. The cap already exists in firmware as the daily frame budget: ship it with a safe default and show it as one number. | P0 |
| I-2 | Live cost estimate next to the settings: calls and dollars per day at the current settings, plus estimated spend so far today. Until then, the Costs docs page (D-6) gives a table. | Post-MVP |
| I-3 | Indexing schedule, for example weekdays 8:00 to 20:00 only. Recording continues outside it. | P1 |
| I-4 | When the cap is reached, indexing pauses until midnight local time and Health says so. Recording never stops for indexing, budget, chat or network trouble (existing rule). | P0 |
| I-5 | The camera writes a keyframe record for every keyframe, whether or not a model runs: with indexing off, with no model key, while the cap (I-4) or a schedule (I-3) pauses indexing, and when a model call fails. A camera with no model key is fully set up and useful (live view, recording, a motion timeline). Today no record is written unless captions or JEV are on, so that history could never be annotated later (I-7). | P0 |
| I-6 | Index records say what produced each part. Fields a model did not produce are left out, not written empty. `source` is `camera`. `model` names the caption model and appears only with a caption; `watch_model` names the noul model and appears only with `watch`. `skip` gives the reason no model ran (`off`, `no_key`, `budget`, `schedule`, `error`). `seg`, `frame` and `t` together identify the keyframe. Exact shape: `firmware-repo-plan.md` section 16.2. Fixed before the golden files (T-9) are written. | P0 |
| I-7 | Inference from outside the camera: an agent (Cursor, Claude Code, a batch job on another machine) lists keyframes that lack a caption or noul score, fetches the masked frames, runs its own model and writes the results back to the camera as annotations. Annotations sync both ways between camera and companion. Design: `firmware-repo-plan.md` section 16. | Post-MVP |
| I-8 | Webhooks for outside annotations: a camera setting chooses whether noul webhooks fire for annotations from the camera only, or also from tokens the owner marks as trusted (for example a remote machine that runs all inference in batch). Off by default, so a late annotation on an old frame does not raise a "now" alert. | Post-MVP |

### 4.5 Privacy: face masking (F)

Top priority before release. Built in the component `privacy` (esp-dl face
detector) and on by default.

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| F-1 | Every frame that leaves the camera is face-masked: frames and clips served to the browser, frames sent to model providers for captions, JEV and chat, and anything relayed to the cloud. | P0 |
| F-2 | Fail closed: if the detector is not ready or fails, the whole frame is masked; if masking times out, nothing is sent. (Prototype behavior; keep it.) | P0 |
| F-3 | Masking runs below the recorder's priority. The recorder never waits on it. | P0 |
| F-4 | Video on the SD card is not masked. The docs say so plainly: whoever holds the card sees faces. | P0 |
| F-5 | Responses carry `X-Cambot-Privacy` (pass, clear, masked, whole), and the companion shows a small badge on masked frames. | P0 |
| F-6 | Measure and publish: detection time per frame, live-view frame rate with masking on, and miss rate on a small test set (profile faces, safety glasses, masks, small faces at bench distance). Document the known misses. | P0 |
| F-7 | Masking is on by default. The owner can turn it off (decision Q-2): setting `face_mask`, the **Face masking** switch on the camera card, and `POST /api/v1/privacy`. It applies at once and survives a restart. Turning it off asks for confirmation, because frames then leave unmasked, including frames sent to model providers. Status and every response show the state (`X-Cambot-Privacy: off`). | P0 |
| F-8 | Partition layout fits the face model (the prototype needs a 4 MB app). See R-2. | P0 |
| F-9 | Two detectors are built in, chosen by setting `face_model` and loaded once at boot: **accurate** (default, ESPDet-Pico 416) and **fast** (MSR+MNP). A change applies at the next restart; loading a model while the camera is busy can briefly use up internal RAM. | P0 |
| F-10 | Skip the face search for a frame that has not changed since the last frame the detector found clear (32×24 brightness grid, any cell moving by more than 12 of 255 counts as a change), with a full search at least every 10 s and always after a frame with faces. Faces are rare in lab footage, so most frames cost milliseconds. | P0 |
| F-11 | Masking status for the MVP, measured December 2026 on the dev board at 640×480 (table below). Publish it with the known misses: faces cut off at the frame edge, and small faces far away with the fast model. | P0 |
| F-12 | Stronger masking for labs that need it, after the MVP: (a) keep a found face masked for about a second after the detector loses it; (b) mask the head area of a detected person when no face is found (profiles, goggles); (c) send frames to a masking helper on a computer on the same LAN, with the camera falling back to its own masking or a whole-frame mask when the helper is unreachable, so no frame leaves the site unmasked; (d) a cloud detector only as an explicit opt-in, since the unmasked frame leaves the site; (e) a faster chip (ESP32-P4) in a later board. | Post-MVP |

Measured on the dev board (ESP32-S3, 8 MB PSRAM, OV3660, 640×480 JPEG):

| | Fast (MSR+MNP) | Accurate (ESPDet-Pico 416, default) |
|---|---|---|
| Faces masked, owner's informal test | about 75%; misses profiles, glasses and distant faces | masked in every frame checked at the desk, including side-on with glasses |
| Time to search one frame | about 150–165 ms | about 0.9–1.0 s with no face; about 1.5 s when a face is masked and re-encoded |
| Unchanged frame (F-10) | a few ms after decode | a few ms after decode |
| Masking off | frame sent as recorded | frame sent as recorded |
| Model memory | about 0.4 MB PSRAM, 13 KB internal | about 1.6 MB PSRAM, under 25 KB internal |

Live view with the accurate model refreshes every 2 s by default. Recording to the
card never waits for masking.

### 4.6 Security (X)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| X-1 | The companion, agents and scripts use per-client API tokens sent as `Authorization: Bearer`, created with the admin password and revoked from the companion. The current shared bearer password is replaced. Browser cookie login on the camera comes with A-14. | P0 |
| X-2 | Login rate limiting: 5 failures, then a growing delay. | P0 |
| X-3 | Passwords stored as a salted hash (PBKDF2 or similar) in NVS; minimum 10 characters. | P0 |
| X-4 | No secret appears in logs, the support bundle, the serial console, or any API response. | P0 |
| X-5 | Plain HTTP between the companion and the camera is a known limit. The docs say what that means (on a shared network, someone sniffing traffic could read the password) and recommend a lab-only network. HTTPS with a per-device certificate is P2. | P0 (doc) |
| X-6 | NVS encryption and flash encryption. | P2 |

### 4.7 Updates and reliability (R)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| R-1 | Firmware update over Wi-Fi from the companion. The flash holds two firmware slots; the camera writes the new image into the spare slot while it keeps recording, reboots into it, and switches back by itself if the new image does not come up. Settings, keys and recordings are kept. Start with uploading a `.bin` from GitHub Releases; add **Check for update** after that. | Post-MVP, first |
| R-2 | **Lay out the flash for over-the-air updates now**, even though R-1 comes later. The partition table and the bootloader's rollback setting can only be changed over USB, so every unit shipped with today's single-slot layout could never update over Wi-Fi. Proposal for 16 MB: NVS 64 KB, OTA data, PHY, two 6 MB app slots, core dump 64 KB, the rest reserved. Enable app rollback in the bootloader. Face masking needs the larger app slot anyway. | P0 |
| R-3 | Release builds in CI from a tag: firmware binary, web flasher manifest, checksums. | P0 |
| R-4 | Watchdog and a crash counter: after 3 crashes in 10 minutes, boot with indexing off and show it on Health. | P1 |
| R-5 | Status LED: blinking for setup mode, solid for connected, fast blink for a fault. The FORIOT board's LED and its GPIO are TBV. | P1 |

### 4.8 Documentation (D)

User-facing docs are a separate site from the design documents, written for
the grad student, not for contributors. Recommended: one site on a3analytics.ai
(GitHub Pages while testing) that holds the docs. The setup page and browser
flasher join it after the MVP (S-12).

| ID | Page | P |
|-----|------------------------------------------------------------|-----|
| D-1 | **Quick start** for a pre-flashed camera (one page, mostly pictures) | P0 |
| D-2 | **Build your own**: parts, printing, assembly, flashing in the browser, and the agent fallback with its prompt | P0 |
| D-3 | **Set up and aim**: Wi-Fi, installing the companion, admin password, keys, the Scene page | P0 |
| D-4 | **Use it**: live view, timeline, asking questions, writing good watch questions, clips | P0 |
| D-5 | **Privacy and data**: what leaves the camera and where it goes, face masking and its limits, what stays on the card, how to wipe it, a printable "camera in use" sign | P0 |
| D-6 | **Costs**: what indexing costs per day at typical settings for each provider | P0 |
| D-7 | **Network requirements and troubleshooting**: use a 2.4 GHz device or IoT network you are allowed to use; the laptop must be on a network that can reach the camera; client isolation, mDNS, blocked NTP; Python install problems | P0 |
| D-8 | **For lab IT**: one page to forward to IT. MAC address, hosts the camera calls (model APIs, NTP), ports, no inbound internet, what data leaves | P0 |
| D-9 | **Connect an AI agent** (MCP) | P1 |
| D-10 | **Reset and recover** (updates by reflashing until R-1 ships) | P0 |
| D-11 | FAQ and how to give feedback | P0 |

### 4.9 Pilot operations (us)

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| O-1 | Unit preparation script: flash the release, write the camera name, run a self-test (camera, SD, PSRAM, Bluetooth), print the sticker. | P0 |
| O-2 | Pilot kit: camera, SD card, USB-C data cable, 5 V supply, magnet foot, one-page quick start. | P0 |
| O-3 | Feedback: a short intake form, a check-in after 1 and 3 weeks, and a GitHub issue template that asks for the support bundle. No telemetry from the camera. | P0 |
| O-4 | SLAS demo: two cameras on a running instrument, a pre-indexed history to ask about, and one unit set up live from the box at the booth. Rehearse on a booth-like network (phone hotspot), not the venue Wi-Fi. | P0 |

### 4.10 Testing (T)

**Goal:** anyone can change the firmware, the companion or the setup page and
know within minutes whether they broke something, without a camera on the
desk. Runs on a dev board catch what the simulator cannot.

**Today:** CI runs the host tests and builds the firmware on every pull
request: Python code, the companion against fake cameras, and the plain-C
firmware logic with sanitizers. The contract suite (`test/contract/`) and the
checks in `test/hil/` are run by hand against a camera. Logic that still sits in
files that need ESP-IDF to compile (`recorder_http.c`, `indexer.c`,
`bringup.c`) has no host tests.

**Rule for contributors:** every bug fix adds a test at the lowest layer that
would have caught it. A change to the recorder, face masking or the flash
layout needs a hardware run before merge.
`test/hil/smoke.py` is the first part of that run: it records, lists, fetches
recorded pictures and plays a clip on the camera ([how to run it](../../test/hil/README.md)).

Five layers, fastest first:

| Layer | What it tests | Runs where, when |
|------------------|----------------------------------|------------------------------|
| 1. Host unit tests | Firmware logic compiled for the laptop; Python host code and the companion; UI logic | CI on every push, under a minute |
| 2. Contract tests | The camera's REST and MCP API against a written spec | CI against the simulator; on hardware before release |
| 3. Browser end-to-end | Companion: find a camera, first-run setup, live view, Scene page, Ask, against the simulator and a fake model server | CI on every push |
| 4. Dev board | Flashing, Wi-Fi setup, recording, memory and the API on a real board | During development, before merge for risky changes, before release |
| 5. People | Setup from the box, including installing the companion, on clean laptops by people outside the team | Before release |

**Layer 1: host unit tests.** New firmware logic is written as plain C with no
ESP-IDF calls, and the ESP-IDF files stay thin glue around it, as `motion.c`
and `idx.c` already are. That makes it testable on a laptop with address and
undefined-behavior sanitizers on. MVP candidates: config validation and NVS
schema versions, password hashing, sessions and login rate limiting, the
setup code, Improv message parsing, query and time-range parsing, the daily
cap, and translating chat requests between OpenAI and Anthropic formats. The
companion's agent loop and provider code are tested with pytest; any UI logic
worth testing alone gets Vitest.

**Layer 2: contract tests.** Write the camera API down once: an OpenAPI file
for REST and the MCP tool schemas already in `host/cambot_mcp`. One pytest
suite checks every route and tool against it: shapes, auth required or not,
error codes, size limits. It runs against two targets: a **LAN simulator** in
this repo (Python, serving recorded footage and index files, adapted from the
`cambot_platform` simulator) in CI, and the dev board. Running
the same suite on both is what keeps the simulator honest.

**Layer 3: browser end-to-end.** Playwright drives the companion UI pointed at
the simulator. A **fake model server** speaks the OpenAI and Anthropic APIs and
replays scripted answers, including tool calls, so chat tests are fixed,
fast and free. A separate nightly job makes a few real calls to each provider
with keys held as CI secrets (the existing `live` tests).

**Layer 4: dev board.** A board stays plugged into the developer's laptop
by USB during development. One command (`pytest -m hil`, extending
`test/hil/`) flashes the build, sets Wi-Fi over Improv serial, runs the
contract suite against the camera, then checks:

- **Recording:** frame rate and dropped frames while indexing, masking, chat
  tool calls and three live viewers run at once.
- **Memory:** lowest free heap and PSRAM over the run, against a floor.
- **Face masking, light:** a forced-failure hook proves frames are masked
  whole or not sent when the detector fails, and a small set of test photos
  shown to the camera confirms that faces in `frame.jpg`, live view and
  model requests come out masked. Checked by eye for now.

A dedicated bench rig (a second board running nightly, a stronger face
detector scanning everything the camera sends out, overnight soak runs) is
deferred until the dev board stops being enough.

**Layer 5: people.** The release checklist: the browser flasher and the agent
path on clean macOS, Windows and Linux laptops; installing and opening the
companion on the same laptops; Bluetooth setup from a factory-reset camera;
and the five hallway tests.

**Formats that must not break.** Golden files pin the SD card layout, the
index JSONL records and the NVS config schema. Old fixtures must still load
in new code, which matters most once over-the-air updates ship.

| ID | Requirement | P |
|-----|------------------------------------------------------------|-----|
| T-1 | CI on every push: Python tests, host C tests with sanitizers, firmware builds for every configuration (release, masking, cloud), and a size check that fails if the app image outgrows its slot. | P0 |
| T-2 | New firmware logic lives in ESP-IDF-free C files with host unit tests. | P0 |
| T-3 | API spec (OpenAPI plus MCP schemas) and a contract suite that runs against the simulator and a camera. | P0 |
| T-4 | LAN simulator in this repo, serving recorded footage and index data. | P0 |
| T-5 | Fake model server and Playwright tests for finding a camera, first-run setup, live view, Scene page and one Ask question. | P0 |
| T-6 | Dev-board test command: flash, Improv setup, contract suite, recording rate, memory floor. Run during development and on every release candidate. | P0 |
| T-7 | Light face-masking checks: forced-failure test for fail-closed behavior, and a small photo set (a few dozen, covering the cases in F-6) checked on every outgoing path. | P0 |
| T-8 | Dedicated bench rig: nightly runs, a stronger detector scanning all outgoing frames, overnight soak. | Post-MVP |
| T-9 | Golden-file tests for the SD card layout, index records and NVS config schema. Write the index fixtures after the record shape in I-6 lands, and include a record with no model output. | P1 |
| T-10 | Fuzz tests for the parsers that read network input (HTTP queries, Improv, JSON bodies). | P2 |

## 5. Case requirements for the Astra redesign

The case is redesigned separately in Astra. Setup adds these needs; dimensions
remain in `astra-mechanical-spec.md`.

- BOOT and RST reachable from outside, for example through pinholes.
- The status LED visible from outside (light pipe or window).
- SD card removable without disassembly.
- The TTL USB-C port reachable for power and flashing.
- A flat area for the sticker (QR code and camera name).
- Nothing conductive over the module antenna.

## 6. What happens to existing pieces

| Piece | MVP role |
|---|---|
| `fixr/registrar/serve.py` | Becomes the `cambot` companion. Its working logic (index sync into SQLite, ask, noul scoring, model adapters) moves into the package; its inline UI is replaced by the static bundle (A-3). The old registrar stays runnable until the companion covers it, then is removed. |
| Camera registration (`POST /api/register`) | Removed from the release build. The companion finds cameras by mDNS or IP address (A-4); `CAMBOT_REGISTRAR_URL` leaves the camera's settings. |
| `secrets.h` | Optional development defaults only. |
| `fixr/SETUP.md` | Rewritten for the agent path: flash the release binary with esptool (L-3), then hand over to Bluetooth or USB Wi-Fi setup. Building from source becomes its own section. The agent contract (section 0) stays. |
| Cambot Cloud firmware work (claim, relay) | Kept behind a build option, off in the public release, unless Q-3 says otherwise. |
| Face-blur prototype branch | Merged; masking is in the default build. |

## 7. Firmware budget

| Resource | Today | MVP adds | Note |
|---|---|---|---|
| App image | 2.9 MB in a 6 MB slot | NimBLE; the admin UI only if A-14 is built | R-2 done |
| Flash | 16 MB | Two 6 MB OTA slots | Fits |
| PSRAM | 8 MB | Face detection buffers, one shared masked frame (P-5) | Measure with masking, chat tool calls and live viewers together (TBV) |
| Internal RAM | Tight with Wi-Fi and TLS | BLE during setup only | S-5 frees BLE after setup |
| CPU | Recorder on core 1, indexer on core 0 | Masking on every outbound frame | F-6 measures it |

## 8. Plan to January

Assuming SLAS starts in the last week of January and a feature freeze one week
before it. Holidays leave about five working weeks.

Two tracks run in parallel from week 2. They meet at the camera API spec,
written first.

| Weeks | Firmware track | Companion track | Exit check |
|---|---|---|---|
| 1 | CI with host tests, firmware builds and the size check (T-1). Merge face masking. OTA partition layout and rollback (R-2). Config in NVS. | | A camera boots with no `secrets.h` and masks faces on `frame.jpg` (done) |
| 2 | API spec (T-3). Bluetooth and serial Improv. mDNS service (S-9). Shared masked frame (P-5). Setup page and browser flasher. Release CI. | Package skeleton, LAN simulator (T-4), camera list and Add by IP, **Live** view. | A fresh board goes from USB to Wi-Fi from the web page; the companion shows its live view. **Status (13 Dec):** serial Improv, mDNS, the shared masked frame, the companion skeleton, camera list, Add by IP, mDNS discovery and masked live view are done and checked on hardware. Open: API spec, Bluetooth Improv, setup page and flasher, release CI, LAN simulator |
| 3 | Setup code, tokens, settings, keys and health endpoints (P-1 to P-4). Release-binary agent path in `fixr/SETUP.md`. Keyframe records without a model and the record shape (I-5, I-6; task list in `firmware-repo-plan.md` section 16.6, needs a camera). | First-run setup, Scene page and nouls, Settings, Health, key tests. | Setup from the box to the Scene page with the companion only |
| 4 | Dev-board test command (T-6). Fixes from the companion. | Index history, Timeline, Ask. MCP token and config (C-6). Fake model server and end-to-end tests (T-5). | A test question answered with cited frames |
| 5 | Masking checks (T-7). Release candidate on the dev board. | Docs site. Install tests on clean laptops (L-5). Five hallway tests. Fix what they hit. Freeze. | 4 of 5 testers finish unaided in under 15 minutes |
| Show | SLAS demo; pilot units prepared and shipped after the show. | | |

If time runs short, cut in this order: I-3, A-13, S-7, then the Timeline
(keep Ask). Do not cut live view, face masking, the setup code, MCP tokens
(C-6), the OTA partition layout, or the docs pages marked P0.

**After the MVP, in order:** firmware updates over Wi-Fi (R-1), then the public
setup page (S-12), then the setup chat (C-3) if pilots show people struggle to write nouls, then the cost
estimate (I-2), then inference from outside the camera with two-way annotation
sync (I-7, I-8). Revisit
enterprise Wi-Fi (S-8) only if pilot feedback calls for it.

## 9. Pilot success measures

- Median time from unboxing to the first answered question.
- Share of setups finished without contacting us.
- Cameras still running and asked a question in week 3.
- Number of times a lab found something they did not know (a failed step, an
  unattended run, a missed event). This is the measure that matters.
- Top three setup failures, to fix before a wider release.

## 10. Decisions needed

| # | Decision | Recommendation |
|----|------------------------------|------------------------------|
| Q-1 | License terms (section 11) | **Decided for now (December 2026):** Apache-2.0 for the software, with a use policy that is a request and not a license term (`USE_POLICY.md`) |
| Q-2 | Can a user turn face masking off? | **Decided (December 2026):** yes, from the camera card, with a confirmation; on by default (F-7) |
| Q-3 | Cambot Cloud at SLAS? | Not in the public setup path. Show it at the booth as a preview only if it is solid by week 4 |
| Q-4 | Is iPhone-only setup a P0? | P1 (SoftAP). Pilot users almost all have a laptop with Chrome |
| Q-5 | Proxy model calls through the camera, or let the browser call providers? | **Settled by draft 2:** the companion calls providers directly; no proxy on the camera |
| Q-6 | Do pilot labs pay for their own model usage? | Yes, with their own keys; we provide a cost table in the docs and a default daily cap |
| Q-7 | Package name and install command | `cambot`: published on PyPI on 17 December 2026. Document `pipx install` first, `uvx` second |
| Q-8 | Should the companion also flash and set up Wi-Fi? | **Decided (December 2026):** yes. The setup page runs in the companion (S-11), and on a public website after the MVP (S-12). A command-line `cambot flash` / `cambot wifi` with esptool and Improv serial, for agents and browsers without Web Serial, stays P1 |
| Q-9 | Must the camera run inference itself, or can people bring their own agent? | **Decided (December 2026):** outside inference with two-way annotation sync is post-MVP (I-7, I-8). The MVP keeps on-camera indexing optional and makes the record format ready for it (I-5, I-6, A-12) |

## 11. License options

**Decided for now (December 2026):** keep the licenses below and add
`USE_POLICY.md`, which asks people to watch equipment, not people. It does not
change the licenses. The other options stay here for reference.

Today: software Apache-2.0, hardware CERN-OHL-P-2.0, docs CC BY 4.0. All are
permissive: anyone, including a company, may sell modified cameras or run the
software as a closed service.

| Goal | Change |
|---|---|
| Maximum adoption by labs and institutions | Keep as is. University legal offices approve Apache-2.0 easily. |
| Protect the name, so only we sell "Gizmonic Cambot" units | Keep the licenses and add a trademark policy. Licenses cover code, not the name. |
| Require improvements to come back | Software to GPL-3.0 (or AGPL-3.0 to cover hosted services), hardware to CERN-OHL-S-2.0. Harder for companies to adopt, and still open source. |
| Forbid commercial use | A non-commercial license (for example PolyForm Noncommercial). It is not open source by the usual definition, so the project could no longer be called that. |

Done: every firmware release carries `THIRD_PARTY_NOTICES.txt`, made from the
libraries the build links (`firmware/tools/third_party_notices.py`). ESP-DL and
the face model are MIT. `esp_new_jpeg` may be used on Espressif chips only. The
setup page carries the licenses of its bundled esptool-js. The companion's one
Python dependency, `zeroconf` (LGPL-2.1-or-later), is installed by pip and is not
in our package.

The README, the companion's README (also its PyPI page) and the release notes say
that the camera is not a safety or security device.

Relicensing is simple only while all contributors agree; do it before outside
contributions arrive. A license change applies only to versions published
after it: anyone who downloads the repo before then keeps today's terms for
that copy.

## 12. Status on main (16 December 2026)

Checked against the code on `main`. **Built** means the code is there.
**Tried on a camera** means someone ran it on a real board; passing against a
fake camera or in host tests does not count. Where this differs from the status
note in section 8, this table is newer. Requirements not listed are not started.

| ID | Built | Tried on a camera |
|----------|------------------------------------|------------------------------|
| S-1 | Yes. A build without `secrets.h` boots unconfigured and waits for Wi-Fi over USB | Yes |
| S-3 | Yes, on the setup page, and as a script (`improv_wifi.py`) | Yes, in Chrome on a Mac |
| S-4 | Yes. The page shows the address, code, mDNS name, MAC address and, outside the companion, the install command | Yes, in the companion |
| S-8 | Yes, in `fixr/SETUP.md` | Not applicable |
| S-9 | Yes | Yes |
| S-10 | Yes | Not applicable |
| S-11 | Yes. The companion serves the page and takes over the new camera | Yes, from the companion |
| L-1 | Yes, on the setup page. The PyPI package carries a release's firmware files for it | Yes, from Chrome on a Mac at 115200 baud, on a blank board and over an older install. Keeping settings: from a script only |
| L-2 | Yes, except charge-only cables and missing drivers, which the page can only suggest | Wrong password and unknown network: yes. The rest: fake board only |
| L-3 | Yes. The steps are in `fixr/SETUP.md` S4, option A, with the published v0.1.0 | Yes, v0.1.0: a new install up to waiting for Wi-Fi, and an update that kept the settings |
| A-1 | Yes. 0.1.0 is on PyPI, and CI builds, installs and runs the package on Python 3.10 to 3.14. Clean laptops (L-5) are not tested | Not applicable |
| A-2, A-3 | Yes | Yes |
| A-4 | Yes, including a camera whose address changed | Finding and adding: yes. Address change: no |
| A-5 | Partly. Code, link or BOOT; password, name, time zone. No model keys step; the token goes in a file, not the OS keychain | Yes, from an erased board to a live picture |
| A-6 | Yes, plus pause, orientation and the face masking switch (F-7) | Yes, except pausing and giving way to slow requests |
| A-7 | Yes, on the **Scene and alerts** page: set or clear the JEV, OpenAI and Anthropic keys, last four shown. **Test** for JEV only; it names the error (network, bad key, no credit, rate limit, model not found). The chat key is not in the keychain yet | Yes, with a JEV key on a camera, 18 Dec 2026 |
| A-9 | Partly. Cameras, Live, Timeline and **Scene and alerts**. No Ask, Settings or Health page | Partly. Recorded pictures, 10-second clips and the sync of recorded minutes: yes. The Timeline's clip player in a browser: yes, 1-minute clips with masking off and on |
| A-10 | Partly. Noul editor with starter nouls, **Test** on the live frame, per noul an alert address and "alert when yes or no", and up to four yes/no example pictures per noul (saved from the live frame or uploaded; switch side, delete). No aim grid or scene description field yet | Yes, on a camera: a hand-in-view noul sent Slack alerts, and Telegram alerts through a bot's `sendMessage` address, 18 Dec 2026. Example pictures, 18 Dec 2026: a yes and a no from the live frame, a PNG upload, switch and delete; **Test** scored with them and the Timeline kept scoring |
| A-11 | Camera side only (P-4). No Health page, and the companion does not set the clock. The Scene page shows the alert status: last alert sent and last failure (time, noul, HTTP status, never the address) | See P-4 |
| A-12 | Partly. The cache is not yet rebuilt when its schema version is old | Partly. Copying the index from a card: no |
| P-1, P-2, P-3 | Yes | Yes, with the contract suite |
| P-4 | Yes | Yes, with the contract suite |
| P-5 | Yes | Yes |
| C-6 | Yes, **Connect an AI app** in the companion | Yes, with Cursor. The Claude Code and Claude Desktop settings have not been tried |
| I-1 | Camera side only, through the API | Yes, with the contract suite |
| Noul alerts | Yes. A Slack-style `{"text": ...}` POST when a noul's answer turns to the chosen side. Telegram works with the same POST: the address is `https://api.telegram.org/bot<TOKEN>/sendMessage?chat_id=<CHAT_ID>`, and the companion explains how to make one. Setting `indexing.keep_on` (off by default) restores the caption and watch switches at boot; nothing is scored before the clock is set | Yes, on a camera, 18 Dec 2026: about 1.5 s from picture to Slack's reply, and alerts still sent after a restart with `keep_on`. Telegram: HTTP 200 and the message in the chat, 3.9 s from picture to reply |
| I-4 | Partly. The cap pauses indexing until midnight UTC, not local time | No record of a test |
| F-1, F-3, F-4, F-5 | Yes | Yes, except a long clip |
| F-2 | Yes | Failure paths: no |
| F-6, F-11 | Partly. Times are measured; there is no miss rate on a test set | Yes, informally |
| F-7, F-8, F-9, F-10 | Yes | Yes |
| X-1 | Yes. The companion lists and revokes tokens under **Connect an AI app** | Yes |
| X-2, X-3 | Yes | Yes |
| X-4 | Yes for what exists; there is no support bundle yet | Yes, with the contract suite |
| R-2 | Yes | Layout: yes. Rollback: no record of a test |
| R-3 | Yes. v0.1.1 is the latest | v0.1.0: yes. v0.1.1: a build from `main` with the same change, not the release files |
| T-1 | Yes, for the release and development builds | Not applicable |
| T-2 | Yes, as a rule for new code | Not applicable |
| T-3 | Partly. Spec and contract suite; no simulator to run it against in CI | Yes |

Also built, without a requirement of its own: resetting a forgotten password
with the BOOT button, from the companion. It was tried on a camera.

Not started: Bluetooth (S-2), setup mode and factory reset (S-5, S-6, P-6),
SoftAP (S-7), the clean laptop tests (L-4, L-5), provider choice (A-8), the support bundle (A-13),
chat (C-1 to C-5), the public setup page (S-12), schedules and cost (I-2, I-3), keyframe records without
a model and the new record shape (I-5, I-6), inference from outside the camera
(I-7, I-8), updates, crash counter and
LED (R-1, R-4, R-5), the simulator, end-to-end and dev-board test commands and
the rest of testing (T-4 to T-10), the docs site (D) and pilot operations (O).
