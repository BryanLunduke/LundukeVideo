# Lunduke Video Player application icon

Concept C, a teal retro TV set with rabbit-ear antennas, a navy screen with a white
play triangle, and two cream knobs, as hicolor PNGs. This is the same layout as
Lunduke Video Editor and Lunduke Paint:

    data/icons/hicolor/<size>x<size>/apps/org.lunduke.LundukeVideo.png

Sizes shipped: 16, 24, 32, 48, 64, 128, 256 (meson installs every one of them).

- 16, 24 and 32 are separate pixel-aligned drawings (antennas with bright tips, a
  crisp white play triangle).
- 48 and 64 are the simplified art (no drop shadow, no speaker lines).
- 128 and 256 are the full art.

Do **not** add a scalable app SVG to hicolor: GTK prefers SVG over PNG and would ignore the hand-tuned rasters.

The SVG sources are in data/icons/source/ and are not installed:
org.lunduke.LundukeVideo.svg (full art, 128/256), -48-64.svg (simplified art), and -32/-24/-16.svg (pixel drawings).
