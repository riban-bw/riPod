# iPod Click Wheel Micro firmware

C11, Raspberry Pi Pico SDK 2.x, RP2350.

## Layout

```
firmware/
├── CMakeLists.txt            RP2350 build (Pico SDK)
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
├── sim/                      desktop simulator and tests
└── tools/                    font generator, test-card generator
```

## Building

```sh
cd firmware
./scripts/fetch_deps.sh
export PICO_SDK_PATH=/path/to/pico-sdk        # 2.1.x
cmake -B build -DPICO_BOARD=pico2              # add -DLCD=HD66753 for the original LCD
cmake --build build -j
# hold BOOTSEL, plug in USB, copy build/ipodmicro.uf2 to the RP2350 drive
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
writes `/.ipodmicro/`:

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

## Not implemented yet / ideas

* MP3, FLAC and Opus: add a codec in `codec.c`. minimp3, dr_flac and
  libopus fixed-point are all embeddable.
* Playlists (`.m3u`), On-The-Go playlist, ratings, album art.
* Incremental rescans: compare file sizes and dates instead of a full walk.
* Pause on headphone unplug (the jack switch is wired to spare GP16).
* RP2350 low-power states while playing: lower the clock to about 48 MHz
  when the decoder is well ahead.
