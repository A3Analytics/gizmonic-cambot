# Printable parts — visual index

Click a rendering or filename to open its 3MF. These images are rendered from the files in this directory; they are identification views, not printing instructions. See the [kit build and assembly guide](../README.md) for orientation, supports, hardware and fit-testing.

The case has no landing strip. The cover uses a solid hold-down, not a spring. Arm lengths in the names describe shaft lengths, not overall part length.

## Camera case

[![Camera case: M3 screw bosses · header-pin channels · rear mounting hinge](case_v7_M3.png)](case_v7_M3.3mf)

[case_v7_M3.3mf](case_v7_M3.3mf) — M3 screw bosses · header-pin channels · rear mounting hinge.

## Solid hold-down cover

[![Solid hold-down cover: Camera and LED openings · 10 mm solid PCB hold-down](cover_v7_solid_10mm.png)](cover_v7_solid_10mm.3mf)

[cover_v7_solid_10mm.3mf](cover_v7_solid_10mm.3mf) — Camera and LED openings · 10 mm solid PCB hold-down.

## Dual-magnet foot

[![Dual-magnet foot: Two external magnets mount underneath · removal lip](dual_magnet_foot.png)](dual_magnet_foot.3mf)

[dual_magnet_foot.3mf](dual_magnet_foot.3mf) — Two external magnets mount underneath · removal lip.

## Male connector arm — 25 mm

[![Male connector arm — 25 mm: Short shaft · solid spigot · two-finger end](rod_male_25.png)](rod_male_25.3mf)

[rod_male_25.3mf](rod_male_25.3mf) — Short shaft · solid spigot · two-finger end.

## Male connector arm — 50 mm

[![Male connector arm — 50 mm: Long shaft · solid spigot · two-finger end](rod_male_50.png)](rod_male_50.3mf)

[rod_male_50.3mf](rod_male_50.3mf) — Long shaft · solid spigot · two-finger end.

## Female connector arm — 25 mm

[![Female connector arm — 25 mm: Short shaft · receiving socket · 6-32 locking pilot](rod_female_25_6-32.png)](rod_female_25_6-32.3mf)

[rod_female_25_6-32.3mf](rod_female_25_6-32.3mf) — Short shaft · receiving socket · 6-32 locking pilot.

## Female connector arm — 50 mm

[![Female connector arm — 50 mm: Long shaft · receiving socket · 6-32 locking pilot](rod_female_50_6-32.png)](rod_female_50_6-32.3mf)

[rod_female_50_6-32.3mf](rod_female_50_6-32.3mf) — Long shaft · receiving socket · 6-32 locking pilot.

## Regenerate previews

From the kit directory, with `source/requirements.txt` installed:

```sh
python source/render_previews.py
```

`preview-manifest.json` records the source 3MF checksum for every image. Rendering does not modify printable geometry.
