# riPod

A replacement brain for a 2004 iPod Click Wheel (4th gen, A1059), built
from off-the-shelf modules. A **Pimoroni Pico LiPo 2 XL W** (RP2350B)
provides the processor, USB-C, LiPo charging and Bluetooth, and drives the
original click wheel. A new 801860 LiPo sits on the metal back beside
the boards. Music lives on a 64 GB microSD card (exFAT or FAT32)
instead of the hard drive. MP3, FLAC, Ogg Vorbis and WAV play through a
PCM5102A DAC and a TDA1308 headphone amp to the original jack, or to
Bluetooth headphones. Over Wi-Fi it can also stream from a DLNA media
server on your network. A new 2.0" IPS TFT sits behind the original window. The flex
cables connect through FPC adapter boards, so there is no fine-pitch
soldering and no custom PCB.

The interface copies the iPod's menus: Music → Artists / Albums / Songs /
Genres, Shuffle Songs, Now Playing with scrub and volume, Settings,
Bluetooth, Wi-Fi (choose a network and type its password with the wheel),
Media Servers (browse and stream from DLNA servers), USB disk mode, Wi-Fi
Sync (copy music from a browser over Wi-Fi), and firmware updates over
USB or Wi-Fi without opening the case. A Wi-Fi update falls back to the
old firmware by itself if the new one doesn't start, and the previous
firmware is kept, so Settings → Previous Firmware can go back to it. Bluetooth and Wi-Fi icons in the title bar
show whether each is on and connected. Holding ▶❙❙ puts it into deep sleep;
touching the wheel wakes it where it left off.

A splash screen shows at startup and on waking from sleep. It says
"riPod" unless the card has a `splash.txt` in its root folder. In that
case, the first 4 lines of that file are shown instead (the first line
large), for example an owner's name and contact details.

![riPod UI](docs/img/ui_tft.png)

*(Screenshot from the desktop simulator running the real firmware core.)*

**[Try the simulator in your browser](https://riban-bw.github.io/riPod/sim/)**:
the firmware core compiled to WebAssembly, with an on-screen click wheel.
The documents below are also published at
[riban-bw.github.io/riPod](https://riban-bw.github.io/riPod/).

## Documents

* **[docs/HARDWARE.md](docs/HARDWARE.md)**: the design, including the pin
  map, power and deep sleep, the interface board, audio, click-wheel and
  display wiring, the reverse-engineering procedure for the A1059 flex
  cables, mechanical layout and bring-up.
* **[docs/BOM.md](docs/BOM.md)**: bill of materials.
* **[docs/FIRMWARE.md](docs/FIRMWARE.md)**: architecture, the two-core
  model, power and audio drivers, the library database, the memory
  budget, build options and tests.

## Quick start

Needs the Pico SDK 2.2.0+, the Arm cross-compiler and a host compiler.
On Debian/Ubuntu:
`sudo apt install cmake build-essential git curl unzip gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib`.
See [docs/FIRMWARE.md](docs/FIRMWARE.md#building) for details.

```sh
cd firmware
./scripts/fetch_deps.sh                 # Tremor, minimp3, dr_flac, FatFs
cmake -B build && cmake --build build -j   # needs PICO_SDK_PATH (Pico SDK 2.2.0+)
cd sim && ./run_tests.sh /tmp/ipt       # simulator + tests (sox, oggenc, ffmpeg, python3)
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
make gui                                # -> build/ipodsim-gui
../tools/make_test_card.sh /tmp/card    # or use any folder of music files
./build/ipodsim-gui /tmp/card
```

Usage is `ipodsim-gui [-s scale] [-m] <card_dir> [shot_dir]`. `-s` sets
the integer window scale (default 2) and `-m` mutes audio. `make fatgui`
builds `build-fatfs/ipodsim-gui`, which takes an exFAT/FAT32 disk image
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

### In a browser

`make web WEB_CARD=/tmp/card` builds `build-web/index.html` (with
`index.js`, `.wasm` and `.data`) using Emscripten and its SDL2 port; the
card folder is packed into the page. Serve the folder over HTTP (for
example `python3 -m http.server -d build-web`) and open it. The page adds
an on-screen click wheel and hold switch. The Pages workflow
(`.github/workflows/pages.yml`) builds it with the test card and publishes
it at `/sim/` beside the documents.

### Scripted

The headless simulator has no window. It plays a script of click-wheel
actions, saves screenshots as `.ppm` files and writes all audio output to
`audio_out.wav`.

```sh
cd firmware/sim
make                                    # -> build/ipodsim
../tools/make_test_card.sh /tmp/card    # test library (needs sox, oggenc, ffmpeg), or any music folder
./build/ipodsim /tmp/card demo.script /tmp/out
```

Usage is `ipodsim <card_dir> <script> [out_dir]`, and `out_dir` defaults
to the current directory. The first run scans the library and writes its
database to `<card_dir>/.ripod`.

To run against an exFAT or FAT32 disk image through FatFs instead of a
plain folder:

```sh
make fatsim
./build-fatfs/mkimage /tmp/card.img 64 /tmp/card   # append "fat32" for FAT32
./build-fatfs/ipodsim /tmp/card.img playall.script /tmp/out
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
| `usb on\|off` | Connect or disconnect a simulated computer |
| `picotool bootsel\|reboot` | A picotool request to restart into the bootloader, or back into the firmware |
| `get <path> <status>` | Wi-Fi Sync: a browser GET; fail unless the reply has this status |
| `upload <file> <path> <status>` | Wi-Fi Sync: PUT `<file>` (relative to the card) to `/upload/<path>`; `%XX` escapes allowed in both |
| `put <file> <target> <status>` | Wi-Fi Sync: PUT `<file>` to any target, such as `/firmware` |
| `songs <n>` | Fail unless the library has `<n>` songs |

See `demo.script`, `playall.script`, `sleep.script`, `bt.script`,
`avrcp.script`, `fw.script`, `fwup.script`, `fwprev.script`,
`wifi.script` and `dlna.script` for examples.
The simulator has three fake Wi-Fi networks: "Home Network" (password
`abba1234`), "Cafe Free" (open) and "Neighbour" (`letmein1`). Its
network calls use real sockets, and it sends its DLNA search to the
address in the `SIM_SSDP` environment variable, so it can browse and
stream from `fake_dlna.py` (or a real server that answers there).
`./run_tests.sh [work_dir]` builds every variant and runs all the scripted
checks. More detail is in [docs/FIRMWARE.md](docs/FIRMWARE.md).

## Status

| Part | State |
|---|---|
| UI, library scan/sort/browse, tag parsing, playback control, MP3/FLAC/Vorbis/WAV decode | Runs in the simulator under AddressSanitizer. Scripted tests pass. |
| FatFs on exFAT and FAT32 through `vfs_fatfs.c` | Runs in the simulator against disk images |
| Pico LiPo 2 XL W drivers (PIO wheel, PIO I2S + DMA to the PCM5102A, ST7789, SD SPI, USB MSC and reset interface, deep sleep, battery) | Builds and links with Pico SDK 2.2.0 and arm-none-eabi-gcc 14.2. **Not yet run on hardware.** |
| Bluetooth audio (`src/target/bt_a2dp.c`) | A2DP source with Settings → Bluetooth, and AVRCP for headset buttons, absolute volume and track info. The menu and AVRCP logic run in the simulator against fake headsets. The radio code builds, but **has not run on hardware.** See [FIRMWARE.md](docs/FIRMWARE.md#bluetooth-audio). |
| Wi-Fi: networks, password entry, Wi-Fi Sync (`src/core/ui.c`, `websync.c`, `src/target/wifi.c`) | Menus, password entry, upload page and HTTP server run in the simulator against fake networks. The lwIP and Wi-Fi code builds, but **has not run on hardware.** See [FIRMWARE.md](docs/FIRMWARE.md#wi-fi). |
| Media Servers / DLNA (`src/core/dlna.c`, `http.c`, `stream.c`) | Discovery, browsing and streaming run in the simulator over real sockets against a local test server. The lwIP client code builds, but **has not run on hardware or against real servers.** See [FIRMWARE.md](docs/FIRMWARE.md#media-servers-dlna). |
| Firmware update over Wi-Fi (`src/core/fwupdate.c`, `src/target/fwflash.c`, `pt.json`) | The UF2 check, install, verify, switching back to the previous firmware and the messages run in the simulator. A/B partitions with try-before-you-buy rollback; the flash and bootrom code builds, but **has not run on hardware.** See [FIRMWARE.md](docs/FIRMWARE.md#over-wi-fi). |
| Click-wheel protocol | Packet format from Rockbox. Edge, voltage and idle level need confirming with a logic analyser (HARDWARE.md §7.1). |
