# Yoshi and the Mysterious Book - PS5 0.7.4

An update to 0.7.1. Install it over the old folder: your saves are kept (they live in `/data/yatmb-ps5`). The first
start after the update opens the builder; the build takes about a minute when the object cache from an earlier build
is there, about 30 minutes otherwise.

## Changes

- **Faster book menu:** the GPU now reads the game's memory in place instead of shadow copies refreshed before every
  submission. The Book Hub went from about 25-35 fps to about 42-55 fps on the test console; gameplay stays at 60.
  `shadow = 1` in `yatmb.ini` brings back the old way.
- **L1 + R1 rebuild works:** hold L1 + R1 for a second in the game's first 20 seconds. Before, the check ended during
  the launch animation, while the system still hides the buttons.
- **Faster rebuilds confirmed:** with the object cache, a rebuild took 51-59 s on the console.
- **Home screen backdrop:** the picture files now have the same header as titles whose backdrop shows. A title
  installed before keeps the console's old copies of its icon, name and backdrop: the README's known issues say how
  to renew them over FTP.
- **Builder log:** error messages from the build tools reach `/data/yatmb-ps5/logs/builder.log` (a trap in the PS5's
  C library sent them nowhere).
- **Diagnosis:** `fps_log = 1` (frame rate, no cost) and `profile = 1` (a sampling profiler) in `yatmb.ini`.
- **README:** a buttons table and the `pad_layout = nintendo` option.

Full requirements, install steps and credits: [README](../README.md).
