# ribanPod firmware

C11. Two targets: RP2350 (Raspberry Pi Pico SDK 2.x) and ESP32-S3
(ESP-IDF 5.3 or later, see [ESP32-S3 build](#esp32-s3-build)).

## Layout

```
firmware/
├── CMakeLists.txt            RP2350 build (Pico SDK)
├── esp32s3/                  ESP32-S3 build (ESP-IDF project)
├── scripts/fetch_deps.sh     downloads Tremor + FatFs, patches ffconf.h
├── src/core/                 portable code: no SDK calls, runs in the simulator
│   ├── app.c                 main loop: input → UI, backlight, sleep, disk mode
│   ├── ui.c                  iPod-style menus, Now Playing, scan progress
│   ├── gfx.c, font_*.h       RGB565 framebuffer, anti-aliased fonts
│   ├── input.c               wheel packets → scroll/press/click/hold events
│   ├── library.c             music database: scan, external sort, queries
│   ├── tags.c                Vorbis comment / RIFF INFO reader (streaming)
│   ├── codec.c               Ogg Vorbis (Tremor) and WAV decoding
│   ├── player.c              queue, shuffle, repeat, seek, volume (core 1)
│   ├── settings.c            persistent settings + resume point
│   └── hal.h, vfs.h          the only interfaces to hardware
├── src/target/               RP2350 drivers
│   ├── main.c                core 0 = UI, core 1 = audio
│   ├── clickwheel.c/.pio     PIO receiver for the wheel's serial packets
│   ├── audio_i2s.c/.pio      PIO I2S + DMA ring buffer
│   ├── lcd_st7789.c          SPI + DMA TFT driver
│   ├── lcd_hd66753.c         original iPod LCD (experimental)
│   ├── sd_spi.c              SD card SPI driver + FatFs diskio
│   ├── vfs_fatfs.c           vfs.h on FatFs
│   ├── ffsystem.c            FatFs mutexes shared by both cores
│   ├── usb_msc.c             USB mass storage "disk mode" (TinyUSB)
│   └── hal_rp2350.c          power latch, battery ADC, hold, piezo
├── src/esp32s3/              ESP32-S3 drivers (vfs_fatfs, usb_msc and
│                             usb_descriptors are shared from src/target)
├── sim/                      desktop simulator and tests
└── tools/                    font generator, test-card generator
```

## Building

```sh
cd firmware
./scripts/fetch_deps.sh
export PICO_SDK_PATH=/path/to/pico-sdk        # 2.1.x
cmake -B build -DPICO_BOARD=pico2              # add -DLCD=HD66753 for the original LCD
# or, with Bluetooth audio:
# cmake -B build -DPICO_BOARD=pico2_w -DBLUETOOTH=ON
cmake --build build -j
# hold BOOTSEL, plug in USB, copy build/ribanpod.uf2 to the RP2350 drive
```

Useful `-D` options (add them with `target_compile_definitions` or `CFLAGS`):

| Define | Default | Purpose |
|---|---|---|
| `LCD_MADCTL` | `0x60` | TFT rotation/mirroring |
| `LCD_INVERT` | `1` | TFT colour inversion (IPS panels need it) |
| `WHEEL_INVERT` | `0` | Reverse scroll direction |
| `WHEEL_SAMPLE_FALLING` | `0` | Sample wheel DATA on the falling CLK edge |
| `WHEEL_DEBUG` | `0` | Print raw wheel packets on the UART |
| `HD_ROW_STRIDE_SHIFT`, `HD_INVERT` | `5`, `0` | Original-LCD GRAM addressing and polarity |

## Bluetooth audio (Pico 2 W)

**Not yet built or run on hardware.** Written against Pico SDK 2.1.1 and the
BTstack version it pins. The menu logic runs in the simulator.

`-DBLUETOOTH=ON` (needs `PICO_BOARD=pico2_w` or another CYW43 board) adds
an A2DP source: the player streams to Bluetooth headphones or speakers as
SBC. The ESP32-S3 can't do this (its radio is Bluetooth LE only), and the
plain RP2350 has no radio; both builds compile `src/target/bt_none.c`, and
the menu stays hidden.

* **Menu:** Settings → Bluetooth. Turn it on, choose *Search for Devices*
  (about 10 s; only audio devices are listed), then select a device to pair
  and connect. Select the connected device again to disconnect. Pairing
  uses "just works" or PIN 0000. Link keys live in the last two flash
  sectors; the last headset is saved in `settings.bin` and reconnected at
  boot and after wake.
* **Routing:** while a headset is streaming, the I2S DMA plays silence and
  a 10 ms BTstack timer pulls PCM from the same audio ring
  (`audio_pull()` in `audio_i2s.c`), encodes SBC and sends it. The
  headphone amp is off meanwhile. If the headset disconnects, playback
  pauses (like a phone) and audio returns to the DAC.
* **Sample rate:** a 44.1 ↔ 48 kHz track change suspends the stream,
  renegotiates the rate and restarts it.
* **Where it runs:** BTstack runs from the CYW43 async context (a
  low-priority interrupt on core 0, `pico_cyw43_arch_threadsafe_background`);
  the UI calls in under the same lock. A multicore critical section guards
  the audio ring. Saving link keys pauses core 1 briefly
  (`flash_safe_execute`), so pairing causes a short audio dropout.
* **Memory:** BTstack, the SBC encoder and the CYW43 driver add roughly
  40–60 KB of RAM, which leaves little headroom next to the budget below
  when Tremor's heap is large. Measure on hardware.
* **Remote control (AVRCP):**
  * The headset's play, pause, stop, next, previous and fast-forward/rewind
    buttons control the player (fast-forward and rewind seek 5 s per
    press).
  * Track title, artist, album, track number and play status go to the
    headset, for car stereos and other devices with a display.
  * **Absolute volume:** if the headset supports it, the player sends
    audio at full level and the wheel sets the headset's own volume.
    Volume changes made on the headset show on the player. On connect, the
    player adopts the headset's current volume, and the wired volume comes
    back after disconnecting. Headsets without absolute volume keep
    software volume, and their volume buttons step it by 3 dB.
  * The BTstack side runs in the BTstack context. Commands are queued and
    the UI loop acts on them (`bt_poll()` in `app.c`), so the player is
    only touched from the UI context.
* **Not implemented:** reconnection started by the headset, and AVRCP
  browsing and cover art.

## ESP32-S3 build

**Not yet built with ESP-IDF or run on hardware.** The drivers were
written against the ESP-IDF v6.1 headers.

Use an ESP32-S3 module with PSRAM, such as the ESP32-S3-DevKitC-1 N16R8.
PSRAM holds Tremor's heap and the library sort chunk. Disk mode uses the
S3's native USB.

```sh
cd firmware
./scripts/fetch_deps.sh
cd esp32s3
idf.py set-target esp32s3
idf.py build flash monitor     # console on UART0 (GPIO43/44)
```

`sdkconfig.defaults` assumes octal PSRAM. For a quad-PSRAM module (N8R2 and
similar), use `CONFIG_SPIRAM_MODE_QUAD`. To set C build options such as
`LCD_MADCTL` or `WHEEL_INVERT`, add them to `target_compile_definitions`
in `esp32s3/main/CMakeLists.txt`.

Pin map (`src/esp32s3/board.h`):

| Function | GPIO | Notes |
|---|---|---|
| LCD SCK / MOSI / DC / CS / RST | 39 / 40 / 41 / 42 / 38 | SPI2 at 40 MHz |
| LCD backlight | 21 | LEDC, 25 kHz |
| Wheel DATA / CLK | 4 / 5 | 47 kΩ pull-ups to the always-on rail |
| microSD CLK / CMD / D0–D3 | 12 / 11 / 13, 14, 9, 10 | SDMMC 4-bit, 40 MHz |
| I2S DIN / BCLK / LRCK | 6 / 7 / 15 | PCM5102A, BCLK = 64 fs |
| Amp enable | 16 | |
| Hold switch / charger STAT | 17 / 18 | pulled up |
| Piezo | 47 | LEDC, 4 kHz |
| VBUS detect | 2 | 10k/20k divider; also the USB PHY's VBUS-valid input |
| Battery ADC | 1 | ADC1 channel 0, 1M/1M divider |
| Power latch SET_N / CLR_N | 8 / 48 | as in HARDWARE.md §5.3 |
| USB D− / D+ | 19 / 20 | disk mode |

How it differs from the RP2350 build:

* **Click wheel:** there is no PIO, so every CLK edge raises a GPIO
  interrupt that samples DATA. Packets are framed by the idle gap between
  them (`WHEEL_GAP_US`, default 300). This is fine at tens of kHz;
  confirm the wheel's CLK rate (HARDWARE.md §7.1) before relying on it.
  `WHEEL_SAMPLE_FALLING` and `WHEEL_DEBUG` work as on the RP2350.
* **Audio:** the player fills the same ring of buffers. A feeder task on
  core 1 copies them into the ESP-IDF I2S driver, which sends silence when
  nothing is queued so the DAC's clocks keep running.
* **Storage:** the SDMMC host replaces SPI. The project's own FatFs is
  compiled in, because ESP-IDF's FatFs has exFAT disabled; the top-level
  `CMakeLists.txt` sets `COMPONENTS main` so the two never meet.
* **Tasks:** UI in `app_main` on core 0; decoder (48 KB stack) and I2S
  feeder on core 1.
* **Original LCD:** not supported on this target (`LCD=HD66753` is
  rejected). The S3 has too few free pins with octal PSRAM and 4-bit SD.

## Simulator and tests

```sh
cd firmware/sim
make                     # TFT build      -> build-ST7789/ipodsim
make LCD=HD66753         # mono LCD build -> build-HD66753/ipodsim
make fatsim              # FatFs + disk image build, plus mkimage
make gui                 # interactive SDL2 window -> build-ST7789/ipodsim-gui
./run_tests.sh /tmp/ipt  # needs sox + oggenc to generate the test card
```

`ipodsim-gui` (`sim/sim_gui.c`) runs the same core in an SDL2 window
with live audio and keyboard input; the README lists its key bindings.
It shares `sim_hal.c` with the scripted build through two hooks:
`sim_lcd_hook` (called on every `lcd_update`, so the window keeps
refreshing during a blocking library scan) and `sim_audio_sink` (receives
frames as the virtual clock consumes them). `run_tests.sh` does not build
it, so the tests do not need SDL.

The simulator compiles `src/core` and Tremor unchanged (with
AddressSanitizer). It replaces the HAL with a virtual clock, scripted wheel
input, WAV-file audio output and PPM screenshots. `run_tests.sh` checks:

* a scripted UI walkthrough (menus, playback, volume, scrub, skip,
  settings, hold switch);
* playback of every file in the test library: Vorbis at 44.1 and 48 kHz
  (rate switching), mono, and WAV;
* the external merge sort with 4-record runs produces a database
  byte-identical to the single-run sort;
* the same playback through real FatFs and `vfs_fatfs.c` on **exFAT and
  FAT32** disk images;
* the Bluetooth menu (on, search, connect, disconnect) against two
  simulated headsets (`bt.script`); the simulator always reports a radio;
* the splash screen read from `splash.txt`, at startup and wake (the
  scripted simulator saves the screen shown during each blocking delay of
  1 s or more as `splash_N.ppm`);
* AVRCP (`avrcp.script`): headset buttons, absolute volume both ways, and
  the track and play status reported to the headset;
* the 160×128 4-gray build.

`sim/build-*-fatfs/mkimage card.img 1024 ~/Music` builds an exFAT (or
`fat32`) image with the firmware's own FatFs build. It is handy for
preparing a card with `dd`.

## Runtime architecture

```
core 0 (UI)                                  core 1 (audio)
──────────────────────────────               ───────────────────────────
app_tick() every 0.5 ms                       player_task() loop, WFE-paced
  wheel_poll() ← PIO1 FIFO                      commands ← SPSC ring (16)
  input_feed() → events                         codec_read() → Tremor
  ui_event() → player_*() ──commands──►         volume → audio_buffer_put()
  ui_tick() → render → lcd_update()             DMA IRQ → PIO0 I2S
  ◄──── player_get_info() (seqlock snapshot) ── info: track, pos, state
  usb_task() (disk mode)
Both cores use FatFs. Volume access is serialised by FF_FS_REENTRANT mutexes,
and each core has its own file handles (lib_handle_t).
```

* **Audio buffering:** 8 × 1024-frame buffers (186 ms at 44.1 kHz). This
  absorbs SD latency while the UI reads the library. When the ring is
  empty or paused, the DMA plays a silence buffer so BCLK keeps running
  (no DAC re-lock pops).
* **Sample-rate changes** wait for the ring to drain, then retune the PIO
  clock divider. Tracks at the same rate play gaplessly.
* **Elapsed time** = decoded frames − frames still queued. This keeps
  Now Playing in sync with what you hear.

## Music library database

The first boot (or Settings → Rescan Library, or a write from USB disk
mode) walks the card. It indexes `.ogg`, `.oga` and `.wav` files and
writes `/.ribanpod/`:

| File | Content |
|---|---|
| `tracks.bin` | 512-byte `track_t` per song (one SD sector): path, title, artist, album, album artist, genre, track/disc/year, duration, codec |
| `idx_title/artist/album/genre.bin` | `uint16` track ids in sort order |
| `grp_artist/artalb/album/genre.bin` | `group_t` ranges into an index (name, start, count, sub-groups) |
| `lib.bin` | header with counts |
| `settings.bin` | settings + resume point |

* **Tags:** Vorbis comments are parsed as a stream, keeping only the first
  160 bytes of each field. Multi-megabyte embedded cover art is skipped,
  not loaded. Duration comes from the last Ogg page's granule position.
  Missing tags fall back to `Artist/Album/NN Title.ogg` folder names.
* **Sorting:** keys are case- and accent-folded, and a leading "The " is
  ignored, as on the iPod. The sort is an external merge: 1024-record
  (128 KB) sorted runs on the card, then a k-way merge. Memory use is
  fixed no matter how big the library is (up to 30,000 tracks).
* **Albums:** grouped by album + album artist. An album whose tracks have
  different artists and no album-artist tag is labelled "Various Artists".
* **Browsing:** each visible row is one or two sector reads, cached per
  view, so scrolling a 10,000-song list only reads the new rows.
* **Shuffle:** a keyed Feistel permutation of the play range (no RAM per
  song). The chosen song plays first.

## Memory budget (RP2350, 520 KB SRAM)

| Item | Size |
|---|---|
| Framebuffer, 320×240 RGB565 | 150 KB (40 KB for the 160×128 LCD) |
| Audio ring | 32 KB |
| Core 1 stack (Tremor uses `alloca`) | 48 KB |
| Core 0 stack | 16 KB |
| Tremor heap per open file | typically 60–200 KB |
| Library scan (only while playback is stopped) | 128 KB sort chunk + ≈20 KB |
| FatFs, label cache, misc | ≈20 KB |

## UI behaviour (click wheel)

| Input | Menus | Now Playing |
|---|---|---|
| Spin | Move selection (accelerates when spun fast); clicker ticks | Volume (overlay); in scrub mode, seek ±3 s per step |
| Centre | Select | Toggle scrub mode |
| MENU | Back | Back |
| MENU, hold | Backlight on/off | same |
| ▶❙❙ | Play/pause | same |
| ▶❙❙, hold 2 s | Sleep: saves the resume point, then powers off | same |
| ⏭ / ⏮ | Next / previous (previous restarts the song after 3 s) | same |
| ⏭ / ⏮, hold | Fast-forward / rewind with increasing speed | same |
| HOLD switch | Ignores all input; lock icon in the title bar | same |

## Splash screen

`ui_splash()` draws a splash at startup (after the card mounts, since it
reads the card) and on wake. It stays up for at least `SPLASH_MS`
(1.5 s), overlapping the library load. The text comes from `/splash.txt`
on the card:

* up to `SPLASH_LINES` (4) lines; the first in the large Now Playing
  font, the rest in the menu font, all centred;
* UTF-8 (a BOM is skipped), with LF or CRLF line endings; spaces around each
  line are trimmed, blank lines at the start and end are dropped, and
  blank lines in between are kept as gaps;
* only the first 255 bytes are read, and long lines are cut off at the
  screen edge;
* a missing or blank file gives `FW_NAME` ("ribanPod").

The library folder was renamed from `/.ipodmicro` to `/.ribanpod` along
with the rebrand. At boot, `app_init()` renames an old folder if there is
no new one, so settings and the library database carry over.

## Not implemented yet / ideas

* MP3, FLAC and Opus: add a codec in `codec.c`. minimp3, dr_flac and
  libopus fixed-point are all embeddable.
* Playlists (`.m3u`), On-The-Go playlist, ratings, album art.
* Incremental rescans: compare file sizes and dates instead of a full walk.
* Pause on headphone unplug (the jack switch is wired to spare GP16).
* RP2350 low-power states while playing: lower the clock to about 48 MHz
  when the decoder is well ahead.
