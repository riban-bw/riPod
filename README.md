# ribanPod

A replacement brain for a 2004 iPod Click Wheel (4th gen, A1059). An RP2350
microcontroller (or, as an alternative, an ESP32-S3) drives the original
click wheel. Music lives on a 64 GB
microSD card (exFAT or FAT32) instead of the 40 GB hard drive. Ogg Vorbis
(and WAV) plays through a PCM5102A DAC and a headphone amp. The interface
copies the iPod's menus: Music → Artists / Albums / Songs / Genres,
Shuffle Songs, Now Playing with scrub and volume, Settings, and USB disk
mode.

A splash screen shows at startup and on waking from sleep. It says
"ribanPod" unless the card has a `splash.txt` in its root folder. In that
case, the first 4 lines of that file are shown instead (the first line
large), for example an owner's name and contact details.

![TFT build](docs/img/ui_tft.png)

The original 160×128 grayscale LCD is supported as an experimental option:

![Original LCD build](docs/img/ui_mono.png)

*(Screenshots come from the desktop simulator running the real firmware
core.)*

## Documents

* **[docs/HARDWARE.md](docs/HARDWARE.md)**: schematic-level design,
  including the pin map, power and soft-off latch, audio chain, click-wheel
  and LCD interfacing, BOM, the reverse-engineering procedure for the
  A1059 flex cables, and breadboard bring-up.
* **[docs/FIRMWARE.md](docs/FIRMWARE.md)**: architecture, the two-core
  model, the library database, the memory budget, build options and
  tests.

## Quick start

```sh
cd firmware
./scripts/fetch_deps.sh                 # Tremor (Ogg Vorbis) + FatFs
cmake -B build -DPICO_BOARD=pico2 && cmake --build build -j   # needs PICO_SDK_PATH
(cd esp32s3 && idf.py set-target esp32s3 build)                # or ESP32-S3, needs ESP-IDF
# Bluetooth audio: cmake -B build -DPICO_BOARD=pico2_w -DBLUETOOTH=ON
cd sim && ./run_tests.sh /tmp/ipt       # desktop simulator + tests (sox, oggenc)
```

## Simulator

The desktop simulator compiles the real firmware core (`src/core`) under
AddressSanitizer. It comes in two forms: an interactive window you drive
from the keyboard, and a headless version that plays a script of
click-wheel actions for automated tests.

### Interactive

Needs SDL2 (`sudo apt install libsdl2-dev` on Debian/Ubuntu,
`brew install sdl2` on macOS).

```sh
cd firmware/sim
make gui                                # TFT -> build-ST7789/ipodsim-gui
make gui LCD=HD66753                    # original LCD -> build-HD66753/ipodsim-gui
../tools/make_test_card.sh /tmp/card    # or use any folder of .ogg/.wav files
./build-ST7789/ipodsim-gui /tmp/card
```

Usage is `ipodsim-gui [-s scale] [-m] <card_dir> [shot_dir]`. `-s` sets
the integer window scale (default 2 for the TFT, 4 for the original LCD)
and `-m` mutes audio. `make fatgui` builds
`build-ST7789-fatfs/ipodsim-gui`, which takes an exFAT/FAT32 disk image
instead of a folder.

| Key | Click wheel |
|---|---|
| Up / Down, `k` / `j`, mouse wheel | Turn the wheel (hold a key to accelerate) |
| Enter | Select (centre button) |
| Esc, Backspace, `m` | Menu |
| Space, `p` | Play/Pause (hold 2 s to sleep) |
| Left / Right | Previous / Next (hold to seek) |
| `h` | Toggle the hold switch |
| `s`, F12 | Save a screenshot to `shot_dir/shot-NNN.ppm` |
| `q`, Ctrl+Q | Quit |

Keys map to real button presses and releases, so long presses behave as
they do on the device. Simulated time follows the wall clock and audio
plays through your speakers. As on the device, the resume point is saved
only when you put the player to sleep (hold Play), not when you quit.

### Scripted

The headless simulator has no window. It plays a script of click-wheel
actions, saves screenshots as `.ppm` files and writes all audio output to
`audio_out.wav`.

```sh
cd firmware/sim
make                                    # TFT build          -> build-ST7789/ipodsim
make LCD=HD66753                        # original-LCD build -> build-HD66753/ipodsim
../tools/make_test_card.sh /tmp/card    # test library (needs sox, oggenc), or use any folder of .ogg/.wav
./build-ST7789/ipodsim /tmp/card demo.script /tmp/out
```

Usage is `ipodsim <card_dir> <script> [out_dir]`, and `out_dir` defaults
to the current directory. The first run scans the library and writes its
database to `<card_dir>/.ribanpod`.

To run against an exFAT or FAT32 disk image through FatFs instead of a
plain folder:

```sh
make fatsim
./build-ST7789-fatfs/mkimage /tmp/card.img 64 /tmp/card   # append "fat32" for FAT32
./build-ST7789-fatfs/ipodsim /tmp/card.img playall.script /tmp/out
```

Script commands (one per line, `#` starts a comment):

| Command | Effect |
|---|---|
| `wait <ms>` | Advance the virtual clock |
| `scroll <steps>` | Turn the wheel (positive = clockwise) |
| `click <btn>` | Press a button: `menu`, `play`, `next`, `prev`, `select` |
| `hold <btn> <ms>` | Press and hold a button |
| `hold_switch on\|off` | Flip the hold switch |
| `shot <name>` | Save `<out_dir>/<name>.ppm` |
| `expect_audio_ms <min>` | Fail if less audio than this was produced |
| `bt_button <btn>` | Press a button on the simulated Bluetooth headset: `play`, `pause`, `stop`, `next`, `prev`, `ffwd`, `rewind`, `volup`, `voldown` |
| `bt_volume <0-127>` | Change the volume on the simulated headset |

See `demo.script`, `playall.script`, `sleep.script`, `bt.script` and
`avrcp.script` for examples.
`./run_tests.sh [work_dir]` builds every variant and runs all the scripted
checks. More detail is in [docs/FIRMWARE.md](docs/FIRMWARE.md).

## Status

| Part | State |
|---|---|
| UI, library scan/sort/browse, tag parsing, playback control, Vorbis/WAV decode | Runs in the simulator under AddressSanitizer. Scripted tests pass. |
| FatFs on exFAT and FAT32 through `vfs_fatfs.c` | Runs in the simulator against disk images |
| RP2350 drivers (PIO wheel, PIO I2S + DMA, ST7789, SD SPI, USB MSC, power) | Written against Pico SDK 2.1 and syntax-checked. **Not yet built with arm-none-eabi or run on hardware.** |
| Bluetooth audio, Pico 2 W (`src/target/bt_a2dp.c`) | A2DP source with Settings → Bluetooth, and AVRCP for headset buttons, absolute volume and track info. The menu and AVRCP logic run in the simulator against fake headsets. The radio code is written against Pico SDK 2.1.1 and **not yet built or run on hardware.** See [FIRMWARE.md](docs/FIRMWARE.md#bluetooth-audio-pico-2-w). |
| ESP32-S3 port (`src/esp32s3`, `esp32s3/`) | Written against ESP-IDF v6.1 headers. **Not yet built with ESP-IDF or run on hardware.** ST7789 only. See [FIRMWARE.md](docs/FIRMWARE.md#esp32-s3-build). |
| Click-wheel protocol | Packet format from Rockbox. Edge and voltage need confirming with a logic analyser (HARDWARE.md §7.1). |
| Original LCD driver | Experimental. The init sequence and flex pinout need capturing from a working board. |
