---
title: "Gizmonic Cambot: mechanical specification"
subtitle: "M3 case, solid cover, modular arms and dual-magnet foot · W-Mount contract"
author: "Gizmonic Cambot project · open hardware (CERN-OHL-P-2.0)"
date: "Spec rev C · December 2026"
---

## 1. Purpose and deliverables

Document the 3D-printable enclosure and modular mount for the Cambot camera on
the FORIOT ESP32-S3-CAM board, and keep the **W-Mount** interface stable so
community feet and arms can mate with it.

**Source of truth for printable files:** the frozen release under
`hardware/cambot-minimum-petg-kit/` (release **2026-12-14**). That kit ships
STL, STEP and 3MF exports checked by `manifest.json`, CadQuery generators under
`source/`, and a kit README with material settings, hardware and assembly. Edit the
generators, regenerate, and update exports and checksums together.

| Format | Purpose |
|---|---|
| CadQuery Python under `source/` | Parametric edits |
| STEP | CAD interchange |
| STL and oriented 3MF | Printing |
| Plate 3MFs in `plates/` | Grouped print layouts |
| Kit `README.md` + `LICENSE.md` | Print, assembly, provenance |

Units are millimeters. Tolerances not stated are ±0.2 mm on the printed part.

<div class="note">
<strong>Dimensions marked TBV (to be verified)</strong> come from vendor listings
or clone boards, not from calipers. Before freezing geometry that depends on
them, measure a physical board. Every TBV value should stay a top-level
parameter in the generators.
</div>

## 2. System overview (current kit)

The kit has a **full-face M3 screw enclosure** with header-pin locating channels,
a solid PCB hold-down on the cover, modular W-Mount arms, and a dual external-magnet
foot. The historical `cambot-minimum-petg-kit` directory name is retained. No
landing strip, spring, snap retainer or clamp base is included in this release.

| Part | Role |
|---|---|
| `case_v7_M3` | Pin-channel body, four external screw bosses, camera-side `knuckle2` |
| `cover_v7_solid_10mm` | Full face, camera/LED openings and 10 mm rigid hold-down |
| `rod_male_25` / `rod_male_50` | Two-finger arm with 12 mm spigot |
| `rod_female_25_6-32` / `rod_female_50_6-32` | Three-finger arm with bore and 6-32 locking pilot |
| `dual_magnet_foot` | Three-finger base; magnets mount under the plate against steel |

Only five pieces assemble into one mount: case, cover, one male rod, one
female rod, and the foot. The unused rod lengths are alternatives.

| Male + female shafts | Approx. pivot-to-pivot |
|---|---|
| 25 + 25 | 92–96 mm |
| 25 + 50 (or 50 + 25) | 117–121 mm |
| 50 + 50 | 142–146 mm |

These are pivot distances, not steel-to-lens reach. Reach also depends on joint
angles and magnet thickness.

The housing and feet meet at the **W-Mount** (section 6). That interface is the
stable contract. Publish `knuckle2` / `knuckle3` as standalone modules (the kit
already does this in `w_mount.py`).

## 3. Reference board: FORIOT ESP32-S3-CAM

Orientation used throughout: hold the board component side toward you, with the
**antenna end at the top** and the **two USB-C ports on the bottom edge**.
"Front" is the component and camera side; "rear" is the side with the microSD
slot and header pins.

| Feature | Value | Status |
|---|---|---|
| PCB outline | 62.6 × 28.3 mm | Vendor figure, TBV |
| PCB thickness | 1.6 mm | TBV |
| Retention | Header-pin channels and screw cover with solid hold-down; no center posts | New hold-down reach requires fit test |
| Header rows | 2 × 20 pins, 2.54 mm pitch, rows 25.4 mm apart | Count user-confirmed; pitch/row spacing TBV |
| Pre-soldered headers on rear | 8.5 mm total: 3 mm plastic + 5.5 mm exposed metal; plastic ~2 mm wide | User measured; channels reported to fit |
| Main camera-supporting component | Approximately 17 × 20 mm, 4.5 mm above PCB | User estimate; detailed envelope TBV |
| Antenna keep-out | Top ~6 mm of the PCB (module antenna) | Case opening 24 mm for measured 17.7 mm antenna width; longitudinal envelope TBV |
| USB-C ports | Two, on the bottom edge. Label TTL (CH340) and OTG. | Centers TBV |
| USB-C plug overmold clearance | 12.5 × 7.0 mm per plug, minimum | Typical cable |
| Buttons | RST and BOOT near USB edge; cover access holes 2.5 mm | Hole positions TBV |
| Covered LED opening | Center 20 mm from left PCB edge, 25 mm from USB edge; hole 3 mm | Position user-measured; opening reported aligned |
| microSD | Push-push slot on rear; card insertion edge | Access with housing open / unmounted |
| Camera | OV3660 module on a 24-pin 0.5 mm flex, lens on the front | Lens housing ~7 mm, optical lens ~3 mm; flex envelope TBV |

**Camera measurements:** user reports lens center 50 mm from the USB-end PCB edge,
lens front approximately 10 mm above the PCB, plastic barrel about 7 mm diameter.
Transverse lens centering remains a model assumption, though the printed aperture
was reported aligned. The cover retains the existing approximately 18.94 mm
aperture; full-field optical clearance is not yet measured. Header first metal-pin
edge is 11.5 mm from the USB-end PCB edge; pin width 0.64 mm remains assumed.

## 4. Design rules for all parts

| Rule | Value |
|---|---|
| Target printers | 0.4 mm nozzle, 0.2 mm layers, bed ≥ 180 × 180 mm |
| Materials | PLA case fit trials; PETG case fit TBV. PETG arms/foot; PLA finger roots proved brittle. |
| Minimum wall | 1.6 mm (four perimeters at 0.4 mm) |
| Sliding fit | Arms: 12 mm spigot into 12.4 mm bore, ≥ 20 mm engagement |
| Overhangs | Support as noted in the kit README; finger faces parallel to the bed |
| Pivots | M5 bolt through W-Mount fingers with an M5 nut |
| Arm lock | 6-32 machine screw into female-rod pilot; bears on male spigot |
| Magnets | External rubber-coated assemblies under the foot (M4), not glued discs |
| Metal near antenna | Keep mounting hardware clear where possible; new case screws require assembled Wi-Fi/RSSI validation |

Starting PETG profile from the kit: 5 walls, 6 top/bottom layers, 40–50%
infill. Finer layers alone will not correct an interfering fit.

## 5. Body (current kit)

### 5.1 Case (`case_v7_M3`)

- Inner cavity 34 × 67 mm, 2 mm walls and floor. No center PCB posts.
- Pin channels: 1.4 mm wide, 49.7 mm long, rail tops 4.5 mm above the back exterior.
  End stops reach 6.8 mm, below the modeled plastic header underside by 0.7 mm.
- Four external bosses, diameter 8 mm, at x = ±20 mm and y = ±23 mm relative
  to case center. Pilot diameter 2.8 mm, depth 10 mm, lead-in 0.35 mm.
- Existing camera-side two-finger W-Mount and root gussets retained.
- USB end, antenna clearance, SD side access and side vents retained.
- Exported standing on its side, the previously successful case orientation;
  use supports beneath the tray and rear mount, and inspect the first layer.
  The screw axes are horizontal in this orientation. There is no landing strip.
- A 45° rotation leaves the long edge about 3.5 mm above the screw-boss contacts.
  Angled prints failed, including with supports. A brim alone cannot cure this;
  do not treat that rotation as a validated print setup.

### 5.2 Cover (`cover_v7_solid_10mm`)

- 2 mm full front face with camera, LED and button openings.
- Four 3.4 mm screw clearance holes, matching the external bosses.
- 4 × 4 mm rigid contact foot, tapered root, 10.0 mm reach from the lid underside.
  The model predicts contact with the bare PCB without preload; rough component
  surfaces mean the actual contact point and clearance require test-fitting.
- Foot center is x = −0.5 mm, y = −6.3 mm relative to PCB center, left of the LED.
- Print exterior-face-down, foot up, without supports. No spring or snap catches.

### 5.3 Assembly and observed fit

1. Remove support residue; check pin channels and pilot entrances.
2. Drop pre-soldered header pins into their channels. No underneath posts are needed.
3. Place the lid; check camera, LED, antenna, ribbon and USB access, and that the
   foot contacts a clear PCB patch rather than a component. The lid must seat
   without screw force or PCB bending.
4. Start four M3 × 10 mm screws by hand and tighten only snugly. Approximately
   8 mm of screw engages a 10 mm-deep pilot. Verify actual length and seating.
   Stop if a boss splits; do not force screws with a powered driver.

Previous PLA solid-foot tests held the PCB during USB insertion/removal despite
slight play. M3 screws cracked the prior 2.6 mm pilots along layers. This revision
increases pilots to 2.8 mm and foot reach from 9.8 to 10.0 mm; those changes remain
unverified physically. Pilot dimensions reflect printed-fit trials, not standard
M3 tapped-hole dimensions. More perimeters and lower insertion force may help,
but the revision does not establish crack-free performance.

## 6. W-Mount interface (fixed contract)

The W-Mount follows the de facto GoPro finger mount, so off-the-shelf GoPro
accessories work. **Check the final parameters against a genuine GoPro buckle
and adjust until both mate with a firm, wobble-free fit.**

| Parameter | Default | Notes |
|---|---|---|
| `finger_t` | 3.0 | Finger thickness |
| `finger_gap` | 3.2 | Gap between fingers |
| `finger_r` | 7.5 | Outer radius around the pivot |
| `finger_reach` | 9.0 | Pivot center to base surface |
| `bolt_d` | 5.3 | Clearance for M5 |
| Camera / male-rod side (`knuckle2`) | 2 fingers | Total width 9.2 |
| Foot / female-rod side (`knuckle3`) | 3 fingers | Total width 15.4. One outer finger has a captive M5 hex-nut pocket. |
| Bolt | M5 × 25 thumbscrew or socket-head bolt | Verify reach with your hardware |

Print fingers so the layers stack across the finger thickness (finger faces
parallel to the bed). This is intended to reduce layer splitting at the pivot; the integrated case mount is an orientation compromise. Fillet the finger
roots with r = 1.5.

The kit modules live in each generator's `w_mount.py`. Keep them consistent
across housing, arms and foot.

## 7. Arms and foot

### 7.1 Modular arms

| Feature | Spec |
|---|---|
| Shaft lengths | 25 mm and 50 mm (male and female) |
| Spigot / bore | Ø12 mm spigot into Ø12.4 mm bore |
| Engagement | Minimum 20 mm; groove must be fully hidden (20–24 mm insertion) |
| Lock | 6-32 × ~3/8 in machine screw in female pilot; forms thread in PETG by hand |
| Joints | Male rod: `knuckle2`. Female rod: `knuckle3`. |

There is no positive pullout catch; the set screw bears on the spigot. Intended
for occasional repositioning, not continuous adjustment under load.

**Print orientation.** Horizontal with finger faces on the bed. Support round
undersides and projecting fingers; clear the bore before assembly.

### 7.2 Dual-magnet foot (`dual_magnet_foot`)

| Feature | Spec |
|---|---|
| Plate | ~32 mm wide, 6 mm thick, reinforced joint roots |
| Magnet spacing | 56 mm centers |
| Magnets | Two rubber-coated mounting magnets, nominal Ø22 mm with M4 stud/thread (25–30 mm also fit; 32 mm max without overhang) |
| Mounting | Magnets under the flat base, magnetic face against steel; M4 washers (~12 mm OD) in top recesses with metal fasteners |
| Peel lip | Lever the foot off steel at the lip; do not pull on the rods |
| Knuckle | `knuckle3` on the top |

Reference magnet class: rubber-coated outdoor magnetic assembly base, ~8 lb
pull rating (manufacturer figure; not a validated arm working load). Confirm
stud length / thread depth before choosing nuts vs screws; do not crush the
4 mm of PETG under each washer recess.

**Print orientation.** Long side edge, finger faces parallel to the bed; brim
and support on projecting fingers. STEP is assembly orientation; use 3MF/STL
for print orientation.

### 7.3 Hardware for one assembled unit

- 4 × M3 × 10 screws for the cover (2.8 mm printed pilots; fit-test required)
- 2 × M5 × 25 bolts or thumbscrews and 2 × M5 nuts (end pivots)
- 1 × 6-32 machine screw, ~3/8 in (arm lock)
- 2 × rubber-coated magnets with M4 mounting
- 2 × M4 washers (~12 mm OD, ~1 mm thick) plus matching M4 nuts or screws

## 8. Future / deferred parts

The October design brief called for a board kit (`sled`, `front_cover`), a
universal rear shell with SD door, a screw clamp foot and a glued-in magnet
puck. The plain full-face screw cover is now included; the following remain optional follow-ons:

| Deferred part | Intent |
|---|---|
| Optical window / baffles | Optional additions to the existing full-face cover |
| Edge sled | Alternate retention for boards without post fit |
| Screw clamp foot | Shelf / extrusion clamp with printed or steel screw |
| Embedded-magnet puck | Slide-in Ø10 discs glued behind a thin skin |
| Foot template | Minimal `knuckle3` plate for community feet |

If revived, they must mate with the same W-Mount contract in section 6 and must
not break the current housing knuckle geometry.

## 9. Assembly (minimum kit)

1. Test-fit case and cover; seat the PCB and fasten the cover (section 5.3).
2. Fasten the magnets under the foot with washers and M4 hardware.
3. Join foot `knuckle3` to male-rod `knuckle2` with an M5 bolt and nut.
4. Form the 6-32 thread by hand in the empty female bore, back the screw out,
   insert the male spigot to full engagement, set roll, tighten lightly.
5. Join female-rod `knuckle3` to housing `knuckle2` with the second M5 bolt.
6. On vertical steel, orient the magnets to resist the arm's tipping moment.
   Remove by peeling at the foot lip.

Test the complete unit at full extension over a padded surface, including cable
pull. Check slipping, sag, cover seating and finger roots. Do not force binding
joints.

## 10. Acceptance checks

| # | Check | Pass criterion |
|---|---|---|
| 1 | Board fit | Pins seat in channels; cover holds PCB during USB insertion/removal without bending; antenna clears |
| 2 | Ribbon / headers | Camera flex and header pins clear the housing |
| 3 | W-Mount | Mates with printed arms/foot and a genuine GoPro buckle; holds tilt hand-tight |
| 4 | Arm lock | Spigot reaches min engagement; 6-32 holds roll without stripping on first sets |
| 5 | Magnet | Holds on vertical steel at full extension; peel lip works; PETG under washers uncrushed |
| 6 | Printability | Case and mounts print without detachment; pilots do not split; PLA/PETG fits verified separately (pending) |
| 7 | Wi-Fi | RSSI at 5 m is no worse than 6 dB below the bare board with the foot on steel |
| 8 | Checksums | `python source/verify_release.py` passes for the frozen exports |

## 11. Open questions

1. Confirm remaining TBV board dimensions from a physical board, especially
   lens transverse position, USB-C centers and antenna envelope vs the case opening.
2. Validate long-term PETG creep on the arm lock and magnet washer stack.
3. Validate the new screw fit, solid-foot contact, and Wi-Fi/thermal performance
   with the full cover installed; the enclosure is not sealed or weather-rated.
4. If a clamp foot returns, prefer M5 W-Mount compatibility over a one-off
   interface.
