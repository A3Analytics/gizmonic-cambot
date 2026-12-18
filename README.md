# Gizmonic Cambot

### A flight recorder for your lab and factory equipment that your AI agent can rewind.

<p align="center"><img src="assets/cambot-render.jpg" alt="Cambot on its magnetic arm" width="360"></p>

Cambot is a **free, open-source, AI-enabled camera** for monitoring industrial and lab equipment. Stick it to a machine, and it records everything to its own SD card. When a run fails, point your favorite agent at it (works with Claude Code, Codex, Cursor and more) and ask what happened.

- **Under $10 of silicon.** It runs on the ESP32-S3-CAM board, which costs
less than $10 in bulk.
- **Print the case yourself.** The case was designed with OpenAI Astra and  
prints in PLA or PETG. It mounts on a magnetic arm.  The design is modular and the mounting can be easily redesigned.  The stalk can also be extended by printing copies.
- **About 9 days of video on a 64 GB card.** The camera records VGA at
about 3 frames a second to a rolling buffer on its microSD card, and drops the
oldest video when the card is full. On a test camera that is about 280 MB an
hour, or 6.7 GB a day. Busy, detailed scenes fill the card faster.
- **Built for AI agents.** Each camera runs an MCP server, so Claude Code,  
Codex, Cursor and other agents can search its index, pull up the frames  
around a moment and make clips on their own.  The agent can use a vision model to pinpoint the exact moment a failure occurred.
- **Live semantic indexing** *(in progress)*. Vision models caption what the
  camera sees, and TypeSafe.ai decision models answer yes/no questions on
  every frame cheaply enough to run in real time, for example "Alert if you
  see a bent pipette tip."

A demo of an early version: [Cambot on YouTube](https://www.youtube.com/watch?v=MEkpdgEEsck).

## Field test: why did the red liquid never arrive?

An Opentrons OT-2 liquid-handling robot ran a protocol that moves blue liquid,
then red liquid, into a plate. The red never arrived, and the robot's log said
every step succeeded. Two Cambots were watching the deck. We gave Claude Code
the protocol, the log and the two cameras over MCP, and asked it why.

![Close-up camera at the tip rack. Top row: first pickup. Bottom row: second pickup.](assets/field-test-tip-pickup.jpg)

*Close-up camera, about 0.3 s between frames. **Top row, 22:14:01:** the
nozzle presses into tip A1 and rises with a clear tip on it (green). **Bottom
row, 22:14:33:** the nozzle presses into B1, one position over, and rises bare
(red). The log reports this pickup as "succeeded".*

Claude Code lined the log up against the camera clocks, wrote down its
hypotheses before looking at any picture, then checked each against the
frames. It found that the pipette never picked up a tip for the red transfer.
It drew up and dispensed nothing, and the robot reported success. The wide
camera agreed: a tip is visible over the plate and the trash on the first
transfer, and none on the second. The likely reason is that the rack was
already partly used and B1 was empty, because the protocol assumes a full
rack.

## Get started

You need a [camera board](#camera-board), a microSD card, a USB-C **data**
cable, and a Mac, Linux or Windows computer with Chrome or Edge, and Python
3.10 or newer (not on Windows: there is a `cambot.exe`). Only macOS has been tried so far. The camera needs a **2.4 GHz** Wi-Fi
network.

1. **Install the companion app.** With [pipx](https://pipx.pypa.io/stable/installation/):

   ```bash
   pipx install cambot
   cambot
   ```

   It opens `http://127.0.0.1:8766/` in your browser. (`uvx cambot` also works.)
   On Windows, without Python: download `cambot.exe` from the
   [latest release](https://github.com/A3Analytics/gizmonic-cambot/releases/latest)
   and double-click it ([details](companion/README.md#on-windows-without-python)).
   **Windows support is still being tested.** `cambot.exe` builds and passes
   its checks, but it has not been tried on a real Windows PC yet, and the
   current release doesn't include it yet. Expect a SmartScreen warning (the
   file is unsigned), and Chrome or Edge may not see the camera's USB port
   until the CH340 driver is installed.

2. **Insert the SD card** and plug the camera's **TTL** USB-C port into the
   computer.

3. **Install the firmware and join Wi-Fi.** In the companion, choose
   **Set up a new camera** and follow the page. It writes the firmware over USB, from a copy that comes
   with the app, then sends the Wi-Fi name and password to the camera.

4. **Choose the camera's admin password.** The setup page hands the new camera
   to the companion, which asks for a password. From then on the camera is
   saved in the companion.

5. **Connect your agent.** On the camera's **Live** tab, choose
   **Connect an AI app**. It makes a token for that app and shows ready-to-copy
   settings for Claude Code, Cursor or Claude Desktop. Then ask your agent
   something like *"What did the camera see five minutes ago?"*

6. **Mount and aim it.** Print the [case](#3d-printed-mount), stick the magnetic
   foot to something steel, and check the view on the Live tab.

Recording works with no model key. To have the camera caption what it sees,
add an OpenAI API key; see section S7 of the [setup guide](fixr/SETUP.md).

### Or let your agent do it

Point a coding agent (Claude Code, Codex, Cursor and similar) at this
repository and tell it to set up the camera. It follows
[`fixr/SETUP.md`](fixr/SETUP.md) from the top (section 0 is the contract), then
the closest host profile under `fixr/profiles/` (start with
[`macos-arm64`](fixr/profiles/macos-arm64.md) on Apple Silicon Macs). It will
ask you for the Wi-Fi name, the time zone and what the camera watches, and
leave the plugging in and button presses to you. Passwords and keys go into
hidden prompts, never into chat or the repository.

The guide also covers flashing with `esptool` or building from source with
ESP-IDF, and, in section 9, what to do when a camera isn't found, the clock
isn't set, or you forget the password.

### What the companion does today

The companion is in progress. It finds cameras, sets up a new one, resets a
forgotten password, connects AI apps, and shows live view and a timeline of
recordings, captions and scores. The camera keeps recording, indexing and
masking faces without it. Asking questions in plain language, and the pages
for model keys, watch questions and settings, are not in it yet; for those, use
the camera's API or MCP. What the first public release needs, and what is
done, is in [`docs/src/mvp-requirements.md`](docs/src/mvp-requirements.md)
(draft).

## Camera board

The reference board is the **FORIOT ESP32-S3-CAM** with an OV3660 sensor:

| Item | Detail |
|---|---|
| Module | ESP32-S3-WROOM-1 N16R8 (16 MB flash, 8 MB octal PSRAM) |
| Camera | OV3660 on a 24-pin DVP flex |
| Storage | microSD, 1-bit SDMMC |
| USB | Dual USB-C: **TTL** (CH340, flash and logs) and OTG |
| Listing | [Amazon B0GD2BZ9B1](https://www.amazon.com/dp/B0GD2BZ9B1) (often sold as a 3-pack) |

Similar ESP32-S3-CAM layouts from Freenove, Goouuu, and Keyestudio may work; the
firmware pin map today matches this FORIOT board. Use a USB-C **data** cable on
the TTL port at **115200** baud.

## 3D-printed mount

The case was designed with OpenAI Astra and prints in PLA or PETG. The
printable kit in [`hardware/cambot-minimum-petg-kit/`](hardware/cambot-minimum-petg-kit/)
contains an M3 screw case with a solid-hold-down cover, modular arm rods, and a dual-magnet foot
that sticks to steel. Print the three plate 3MFs (or the individual part files),
assemble with the hardware below, and aim the camera. Full print settings,
assembly steps, and generators are in that kit’s README.

The case/cover revision has no sacrificial landing strip. Its enlarged pilots and
longer hold-down need test-fitting; see the kit README for print-orientation limits.

### Bill of materials (one assembled mount)

| Qty | Part | Notes |
|---:|---|---|
| 4 | M3 × 10 mm screws | Case cover; form threads by hand in printed pilots |
| 1 | FORIOT ESP32-S3-CAM (OV3660, N16R8) | Board above |
| 1 | microSD card, 8–128 GB | High-endurance recommended |
| 1 | USB-C data cable | Charge-only cables fail setup |
| 2 | M5 × 25 mm bolts or thumbscrews | End pivots (foot↔arm, arm↔case) |
| 2 | M5 nuts | For the M5 pivots |
| 1 | 6-32 machine screw, ~3/8 in | Arm length lock; form the PETG thread by hand |
| 2 | Rubber-coated mounting magnets, Ø ~22 mm, M4 | Mount **under** the foot, faces to steel |
| 2 | M4 washers, ~12 mm OD × 1 mm | Sit in the foot recesses |
| 2 | M4 screws or nuts | Match magnet stud/thread gender |

Reference magnet: [Radial Magnet 22 mm rubber-coated assembly (SKU 9763)](https://radialmagnet.com/our-magnets/22mm-rubber-coated-outdoor-magnetic-assembly-base-holds-up-to-8-lbs/).
25–30 mm magnets also fit; 32 mm is the maximum without side overhang.

## What’s in the tree

| Path | Role |
|---|---|
| [`fixr/SETUP.md`](fixr/SETUP.md) | Install a camera (person or coding agent) |
| [`companion/`](companion/README.md) | The `cambot` app: find, set up and watch cameras |
| [`fixr/`](fixr/README.md) | Host profiles, secrets env names, LAN registrar (being replaced by the companion) |
| [`firmware/`](firmware/) | ESP-IDF bring-up image |
| [`hardware/cambot-minimum-petg-kit/`](hardware/cambot-minimum-petg-kit/README.md) | M3 case/cover, arms, magnet foot |
| [`docs/`](docs/) | White paper, mechanical spec, software plan |

| Document | Read it for |
|---|---|
| [White paper](docs/src/whitepaper.md) | What it is and how a question becomes an answer |
| [Mechanical spec](docs/src/astra-mechanical-spec.md) | Current PETG kit and W-Mount contract |
| [Firmware / software plan](docs/src/firmware-repo-plan.md) | Tree, API, indexer, registrar, remaining milestones |
| [MVP requirements](docs/src/mvp-requirements.md) | What the first public release needs, and what is done (draft) |
| [Setup guide](fixr/SETUP.md) | End-to-end install and troubleshooting |

## Contributing install tips

If your host differs from the shipped profiles (Linux, Windows, another macOS
layout, serial naming, ESP-IDF path), add `fixr/profiles/<id>.json` and
`fixr/profiles/<id>.md` with the useful notes, keep secrets out, and open a
pull request so other agents can reuse them.

## Use policy

**Cambot is for watching equipment, not people.** Please don't use it for
surveillance. Faces are masked before a picture leaves the camera, but masking
can miss. See [how we want Cambot to be used](USE_POLICY.md). It is a request,
not a license term.

**Cambot is not a safety or security device.** Don't rely on it to protect
people or property, or to raise an alarm.

## Licenses

| Part | License |
|---|---|
| Software | [Apache-2.0](licenses/Apache-2.0.txt) |
| Hardware / CAD | [CERN-OHL-P-2.0](licenses/CERN-OHL-P-2.0.txt) |
| Documentation | [CC BY 4.0](licenses/CC-BY-4.0.txt) |

See [`LICENSE.md`](LICENSE.md) for the split. The printable kit also has
[`hardware/cambot-minimum-petg-kit/LICENSE.md`](hardware/cambot-minimum-petg-kit/LICENSE.md).
