# Yoshi and the Mysterious Book - PS5 0.7.3

A small update to 0.7.1 (0.7.2 was a console test only). Install it over the old folder (your saves are kept, they live in `/data/yatmb-ps5`).

## Changes

- **L1 + R1 rebuild:** now watched for the game's first 20 seconds. Hold L1 + R1 for a second once the game is on
  screen. Before, the check ended during the launch animation, while the system still hides the buttons.

- **Builder log:** error messages from the build tools now reach `/data/yatmb-ps5/logs/builder.log`. Before, a trap
  in the PS5's C library (`fileno` gives a wrong number before a second thread exists) sent them nowhere.
- **Home screen backdrop:** `pic0.dds` and `pic1.dds` now have the same file header as titles whose backdrop shows
  (depth 1, alpha mode set). If the old look stays, delete the tile, restart the PS5 and let the title install again.
- **README:** a buttons table (the game shows Switch button names) and the `pad_layout = nintendo` option.

The first build after this update compiles everything once (about 30 minutes) and fills the object cache; later
rebuilds (L1 + R1 at start, or an update) take a minute or two.

Full requirements, install steps and credits: [README](../README.md).
