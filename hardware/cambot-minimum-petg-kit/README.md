# Cambot camera case and modular mount kit

Release: 2026-12-14. Seven printed pieces: M3 screw case, solid-hold-down cover, four interchangeable rods and a magnet foot. The historical directory name is retained. This revision has no landing strip, spring, snap catches, or clip retainer. Arms and foot geometry are unchanged.

## Print

Browse the [visual parts index](3mf/README.md) to identify each 3MF before downloading.

Open the three files in `plates/`, select your material profile, and configure supports as described below. Each layout fits within 180 × 180 mm before adding brim/support margins. Alternatively use individual files in `3mf/`. Files contain millimeter geometry and orientation, not printer settings or G-code.

|Plate|Parts|Quantity|
|---|---|---|
|01_case_and_solid_cover|case_v7_M3; cover_v7_solid_10mm|1 each|
|02_arms_25_and_50|rod_male_25; rod_female_25_6-32; rod_male_50; rod_female_50_6-32|1 each|
|03_dual_magnet_foot|dual_magnet_foot|1|

Only five pieces are used in a single assembly: case, cover, one male rod, one female rod, and foot. The other two rods are alternative lengths. For the fewest prints, choose male 25 + female 50 and omit the other two rods; this gives approximately 117–121 mm (4.6–4.8 in) between pivots.

|Male + female shaft names|Approximate pivot-to-pivot distance|
|---|---|
|25 + 25|92–96 mm / 3.6–3.8 in|
|25 + 50 (or 50 + 25)|117–121 mm / 4.6–4.8 in|
|50 + 50|142–146 mm / 5.6–5.7 in|

These are pivot distances, not steel-to-lens reach. Camera position also depends on joint angles and magnet thickness.

## Current revisions

- Case: full M3 screw enclosure with the existing rear two-finger W-Mount. Header-pin channels and raised channel ends locate the PCB; no center support posts.
- Cover: full face with camera and LED openings, four screw holes, and a rigid 4 × 4 mm hold-down extending 10.0 mm beneath the lid. No spring or snap catches.
- Screw fit: 8 mm bosses, 2.8 mm nominal pilot diameter, 10 mm pilot depth; lid clearance 3.4 mm. Use four M3 × 10 mm screws (approximately 8 mm engagement).
- Validation status: earlier solid-foot case held the PCB during USB insertion/removal, but M3 screws cracked its 2.6 mm pilots. The enlarged 2.8 mm pilots and 10.0 mm foot (previously 9.8 mm) still require physical testing. Modeled dimensions are not a guarantee of printed fit.
- Arms: existing revision A geometry, 25 and 50 mm shafts. 12 mm spigot, 12.4 mm bore, minimum 20 mm engagement. No change to the sliding fit or direct-thread locking pilot in this bundle.
- Foot: latest dual external-magnet base with peel lip, 56 mm magnet spacing, 32 mm width, 6 mm plate, reinforced joint roots. Magnets mount UNDER the flat base, directly against steel. Top recesses are for fasteners and washers.

## Bill of materials (one assembled unit)

Printed parts (from this kit) plus fasteners and magnets:

| Qty | Part | Purpose |
|---:|---|---|
| 1 | `case_v7_M3` | Camera case with rear W-Mount |
| 1 | `cover_v7_solid_10mm` | Screw cover with solid PCB hold-down |
| 4 | M3 × 10 mm screws | Form threads in printed case pilots; verify length |
| 1 | Male rod (`rod_male_25` or `rod_male_50`) | Arm half toward the foot |
| 1 | Female rod (`rod_female_25_6-32` or `rod_female_50_6-32`) | Arm half toward the case |
| 1 | `dual_magnet_foot` | Steel-surface base |
| 2 | M5 × 25 mm bolts or thumbscrews | End pivots (foot↔male rod, female rod↔case) |
| 2 | M5 nuts | Pair with the M5 pivots; verify bolt reach |
| 1 | 6-32 machine screw, ~3/8 in (≈10 mm) | Locks arm length in the female-rod pilot |
| 2 | Rubber-coated mounting magnets, Ø ~22 mm, M4 | Mount **under** the foot; magnetic faces to steel |
| 2 | M4 washers, ~12 mm OD × ~1 mm thick | Sit in the top recesses over each magnet stud |
| 2 | M4 nuts or screws | Match magnet stud/thread gender |

**Magnets.** Nominal 22 mm diameter with an M4 mounting point. 25–30 mm
alternatives also fit the flat underside; 32 mm is the maximum without side
overhang. The mounting back must be flat. Reference part: [Radial Magnet
22 mm rubber-coated outdoor assembly, SKU 9763](https://radialmagnet.com/our-magnets/22mm-rubber-coated-outdoor-magnetic-assembly-base-holds-up-to-8-lbs/)
(manufacturer lists 22 mm, M4, 8.1 lb pull). Exact thread gender, depth, and
stud projection were not established for every vendor. Pull ratings do not
establish the assembled arm’s working load.

**Arm lock screw.** Start the 6-32 by hand in the 2.8 mm PETG pilot. Do not
force it. No printed clamp screw or nut is used.

**Magnet fasteners.** There is 4 mm of PETG below each washer recess. Confirm
stud length or thread depth before choosing hardware; do not bottom out a
screw or crush the PETG.

## Printing the case and mounts

Starting point: 0.4 mm nozzle, 0.2 mm layers, 5 walls, 6 top/bottom layers, 40–50% infill. Use your proven filament temperatures. Case fit feedback is from PLA; use PETG for the arms and foot, whose finger roots were brittle in PLA. PETG case fit remains unverified. Finer layers alone do not correct an interfering fit.

- Case: supplied standing on its side, the orientation previously printed successfully. Screw axes are horizontal in this orientation. Support the tray and rear mounting overhangs. Use normal supports as a starting point, inspect all initial islands, and add a brim as needed. Sideways screw holes may need cleanup and remain vulnerable to layer splitting.
- Do not simply rotate this strip-free case to 45° and rely on a brim: the screw bosses touch first and the long edge floats approximately 3.5 mm above the bed. That arrangement failed in print trials, including with supports. The separate landing-strip experiment is deliberately excluded from this release.
- Cover: supplied exterior-face-down with the solid foot pointing up; print without supports.
- Inspect the first layer in Preview before printing. These files include geometry only, not supports, brim, material profiles or G-code. The new screw fit is not yet physically validated in this orientation.

- Arms: supplied horizontally with finger faces parallel to the bed. Support round undersides and projecting fingers; inspect the socket bore and remove residue before assembly. Avoid inaccessible support trapped in the bore.
- Foot: supplied on its long side edge, finger faces parallel to the bed. Add a brim and support projecting fingers. Its STEP file is in assembly orientation; use 3MF/STL for the intended print orientation.

Inspect all plates in the slicer, especially brim/support margins on a 180 mm bed. Settings are guidance, not a validated strength specification.

## Assembly

1. Remove supports and clean the pilot holes and pin channels. Test-fit the empty case and cover. Seat the pre-soldered header pins vertically into the channels; there are no center posts. Check antenna, camera ribbon, LED, lens, SD access and both USB plugs. Place the cover and confirm its solid foot lands on the intended clear patch left of the LED, without bending the PCB or pressing a component. The cover must seat without screw force. Start four M3 × 10 mm screws by hand, then tighten only snugly. Stop if a boss cracks or the PCB bends. Do not use a powered driver to force the screws. Nominal pilot size reflects printed-fit trials, not a standard M3 tapping specification.
2. Attach the magnets under the foot with metal fasteners and washers. Magnetic faces must remain exposed to steel.
3. Join the foot's three fingers to the male rod's two fingers with an M5 bolt/nut.
4. With the socket empty, carefully form the locking screw thread by hand. Back the screw out of the bore, then slide in the male spigot. The minimum-engagement groove must be completely hidden (20–24 mm insertion).
5. Set roll angle and tighten the 6-32 screw lightly. It bears on the spigot; there is no positive pullout catch. The direct plastic thread is intended for occasional repositioning.
6. Join the female rod's three fingers to the case's two fingers with the other M5 bolt/nut.
7. On a vertical steel surface, place the magnets vertically to resist the outward arm's gravity-induced tipping moment. Remove by peeling at the foot lip, not pulling on the rods or camera.

Test the complete unit at full extension over a padded surface, including cable pull. Check slipping, sag, cover seating and finger roots. The new pilot fit and hold-down reach, PETG arm tolerance, fasteners, long-term creep, and magnet holding strength require physical validation. Do not force binding joints.

## Repository contents and reproduction

`3mf/`, `stl/`, `step/`: only the seven selected parts. `plates/`: three grouped print layouts. `source/`: original editable generators for housing, arms and foot, plus dependency pins. `checks/`: provenance reports and fresh package validation. `manifest.json`: artifact provenance and SHA-256 checksums.

Install `source/requirements.txt` in a Python virtual environment. To regenerate the case/cover and refresh their packaged exports and checksums, run from this kit directory:

    python source/rebuild_housing.py
    python source/verify_release.py

The housing generator reads `source/housing/source/parameters.json`. The release script replaces only housing exports, plate 01 and housing validation, and refreshes the manifest. It does not modify arms or foot exports. Generated intermediate housing output is ignored by Git.

For arm or foot changes, run `python source/arms/source/build.py` or `python source/magnet-foot/source/build.py`, then deliberately update their packaged exports, plates and manifest. The foot defines dimensions in its build.py; arm parameters are in parameters.json. Optional arm fit coupons are excluded from the release.

Run `python source/verify_release.py` to check this release's printable files. No CAD regeneration or physical tests are implied by these checks.

See LICENSE.md for the inherited design license and provenance.
