# riPod firmware

C11. One target: the **Pimoroni Pico LiPo 2 XL W** (RP2350B with an RM2
Bluetooth module), built with the Raspberry Pi Pico SDK 2.2.0 or later.
The hardware is described in [HARDWARE.md](HARDWARE.md).

## Layout

```
firmware/
├── CMakeLists.txt            firmware build (Pico SDK)
├── pt.json                   flash partition table (firmware A/B), built as pt.uf2
├── boards/                   board header, until a Pico SDK release has it
├── scripts/fetch_deps.sh     downloads Tremor, FatFs, minimp3, dr_flac; patches ffconf.h
├── src/core/                 portable code: no SDK calls, runs in the simulator
│   ├── app.c                 main loop: input → UI, backlight, sleep, disk mode
│   ├── ui.c                  iPod-style menus, Now Playing, scan progress
│   ├── gfx.c, font_*.h       RGB565 framebuffer, anti-aliased fonts
│   ├── input.c               wheel packets → scroll/press/click/hold events
│   ├── library.c             music database: scan, external sort, queries
│   ├── tags.c                Vorbis comment, RIFF INFO, FLAC and ID3 readers (streaming)
│   ├── codec.c               Ogg Vorbis (Tremor), MP3 (minimp3), FLAC (dr_flac), WAV
│   ├── codec_impl.c          the minimp3 and dr_flac implementations
│   ├── stream.c              byte streams for the decoders: card file or http:// URL
│   ├── http.c                small blocking HTTP/1.1 client (ranges, chunked, redirects)
│   ├── dlna.c                DLNA/UPnP media server client: SSDP, Browse, DIDL-Lite
│   ├── player.c              queue, shuffle, repeat, seek, volume (core 1)
│   ├── settings.c            persistent settings + resume point
│   ├── websync.c             Wi-Fi Sync's HTTP server and upload page
│   ├── fwupdate.c            firmware update over Wi-Fi: UF2 check, write, verify
│   └── hal.h, vfs.h          the only interfaces to hardware
├── src/target/               Pico LiPo 2 XL W drivers
│   ├── board.h               pin map
│   ├── main.c                core 0 = UI + Bluetooth, core 1 = audio
│   ├── clickwheel.c/.pio     PIO receiver for the wheel's serial packets
│   ├── audio_i2s.c/.pio      PIO I2S + DMA ring buffer to the PCM5102A,
│   │                         low-rate upsampling, XSMT mute
│   ├── lcd_st7789.c          SPI + DMA TFT driver
│   ├── sd_spi.c              SD card SPI driver + FatFs diskio
│   ├── vfs_fatfs.c           vfs.h on FatFs
│   ├── ffsystem.c            FatFs mutexes shared by both cores
│   ├── usb_msc.c             USB mass storage: LUN 0 the card ("disk mode"),
│   │                         LUN 1 the RIPOD-FW drive (TinyUSB)
│   ├── usb_fwdisk.c          RIPOD-FW: copy ripod.uf2 to it to update
│   ├── usb_reset.c           picotool's reset interface (reboot to bootloader)
│   ├── diag.c                LOG.TXT (log kept across restarts), core 0 watchdog
│   ├── bt_a2dp.c             Bluetooth A2DP source + AVRCP (BTstack)
│   ├── wifi.c, net/          Wi-Fi scan/join, lwIP TCP server + client, SSDP, mDNS
│   ├── fwflash.c             spare firmware partition, TBYB confirm, XIP windows
│   └── hal_rp2350.c          peripheral power, deep sleep, battery, VBUS,
│                             hold, piezo
├── sim/                      desktop simulator and tests
└── tools/                    font generator, test-card and test-UF2 generators
```

## Building

Prerequisites (Debian/Ubuntu package names):

```sh
sudo apt install cmake build-essential git curl unzip \
    gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib
```

`gcc-arm-none-eabi` is the cross-compiler for the RP2350 (Cortex-M33).
`build-essential` is the host compiler: the Pico SDK uses it to build
`picotool` if it is not already installed. `git`, `curl` and `unzip` are
used by `fetch_deps.sh`. If the first `cmake -B build` ran before the
toolchain was installed, delete `build/` and configure again: CMake caches
the failed compiler lookup.

```sh
cd firmware
./scripts/fetch_deps.sh
export PICO_SDK_PATH=/path/to/pico-sdk        # 2.2.0 or later, with submodules
cmake -B build
cmake --build build -j
# first flash: hold BOOT, switch the board off and on with POWER, then
# copy build/pt.uf2 to the RP2350 drive. It restarts into the drive again;
# copy build/ripod.uf2. After that, see below.
```

The build makes two files: `ripod.uf2`, the firmware, and `pt.uf2`, the
flash partition table from `pt.json` (made with `picotool partition
create`). The table only needs loading once.

The board is fixed (`PICO_BOARD=pimoroni_pico_lipo2xl_w`). Its SDK header
is only on the SDK's develop branch so far, so a copy lives in
`firmware/boards/` and `CMakeLists.txt` adds that folder to
`PICO_BOARD_HEADER_DIRS`. The SDK needs its `tinyusb`, `btstack` and
`cyw43-driver` and `lwip` submodules
(`pico_cyw43_arch_lwip_threadsafe_background`).

Core 0 needs a 16 KB stack, but the SDK's linker script only has a 4 KB
scratch bank for it, so `main()` switches core 0 to a static array before
doing anything else. Core 1 gets its 48 KB stack from
`multicore_launch_core1_with_stack()`.

Useful `-D` options (add them with `target_compile_definitions` or `CFLAGS`):

| Define | Default | Purpose |
|---|---|---|
| `LCD_MADCTL` | `0x60` | TFT rotation/mirroring |
| `LCD_INVERT` | `1` | TFT colour inversion (IPS panels need it) |
| `WHEEL_INVERT` | `0` | Reverse scroll direction |
| `WHEEL_SAMPLE_FALLING` | `0` | Sample wheel DATA on the falling CLK edge |
| `WHEEL_DEBUG` | `0` | Print raw wheel packets on the UART |
| `DAC_MIN_FS` | `32000` | Lowest I2S rate sent to the PCM5102A; slower files are repeated 2–4× |

## Updating the firmware

The RP2350's bootloader is in its ROM, so an update can't break it: the
board can always be put back into it and flashed again. It shows up as a
USB drive called **RP2350**; copy `ripod.uf2` to it and the player
restarts into the new firmware (the drive disappears). Settings, the
library and the resume point are kept: they live on the card, and
Bluetooth pairings in the last flash sectors, which the UF2 doesn't cover.

While the player is running, the RIPOD-FW drive (below) is simpler: no
bootloader needed. The bootloader is still the way back when the
firmware doesn't run.

Three ways into the bootloader, with the case closed:

1. **Settings → Update Firmware.** Shows "Connect to a computer" and
   waits up to 2 minutes (MENU cancels). When a computer enumerates the
   player, it saves the resume point and restarts into the bootloader
   instead of entering Disk Mode. If it is already connected (Disk Mode
   ejected), it restarts at once.
2. **Hold MENU + SELECT while waking it.** `main.c` reads the wheel for
   300 ms right after starting the wheel and USB, before the player,
   Bluetooth or the UI, so this still works if those are broken. With a
   computer connected it goes straight to the bootloader; without one it
   continues to the same waiting screen as 1.
3. **picotool**, with the player connected (in Disk Mode or not):

   ```sh
   picotool load -f -x build/ripod.uf2 --vid 0x1209 --pid 0x0001
   # or just: picotool reboot -u -f --vid 0x1209 --pid 0x0001
   ```

   `usb_reset.c` adds picotool's reset interface (vendor class 0xFF,
   subclass 0, protocol 1, the same protocol as the SDK's stdio_usb) as
   interface 1. picotool only looks at Raspberry Pi's VID unless told
   otherwise, hence `--vid/--pid`. On Linux, picotool needs a udev rule
   for VID 0x1209 PID 0x0001 (as for 0x2e8a) or `sudo`. On Windows,
   Microsoft OS 2.0 descriptors bind WinUSB to the interface
   automatically. The request is acknowledged and recorded; the app then
   saves its state and restarts, as in 1.

Notes:

* The bootloader doesn't time out. If the cable is pulled before a UF2
  is copied, the player stays there (screen off, drawing a few mA) until
  it is plugged in again and flashed, or `picotool reboot` is run. That
  is why 1 and 2 wait for a computer first.
* picotool in Disk Mode pulls the drive away from the computer, which
  may warn about an unsafe removal; eject it first to avoid that.
* Firmware that crashes before `main.c` reads the wheel can't be rescued
  this way: open the case and use BOOT + POWER.
* The combo needs the wheel to keep sending packets while the buttons are
  held. **⚠ verify** on hardware (`WHEEL_DEBUG`).
* Every image is built "try before you buy" (TBYB), and the bootrom only
  starts an image that hasn't confirmed itself yet with a flash-update
  boot. Copying to the RP2350 drive and `picotool load -x` do that; a
  plain `picotool reboot` (or `reboot -g`) after `picotool load` doesn't,
  and the board drops back into the bootloader.

### The RIPOD-FW drive

Next to the card, the player always shows a second USB drive, 16 MB,
called **RIPOD-FW** (LUN 1 of the same mass-storage interface, so a
computer sees two disks). Copy `ripod.uf2` to it: the player writes the
image into the spare partition, reads it back, checks it is riPod
firmware, and restarts into it on trial, as a Wi-Fi update does. If the
new firmware doesn't start properly, the bootrom goes back to the old
one. It needs the partition table (`pt.uf2`, first-time setup below);
without it, or for a UF2 that isn't riPod firmware, the copy fails with
an I/O error and `INFO_UF2.TXT` says why.

`usb_fwdisk.c` makes the drive up as it is read: a FAT16 volume with
`INFO_UF2.TXT` (version and status) and `LOG.TXT` (see Diagnostics).
Writes are looked at a sector at a time; only UF2 blocks for the RP2350
(Arm, secure) are used, the rest (the computer's FAT and directory
updates) are ignored, like the bootloader's own drive. Blocks may arrive
in any order; a pause of more than 3 s starts over. The player restarts
once the image is complete and the computer has stopped writing for a
second, so it may warn that the drive went away. A 1.5 MB UF2 takes
about 18 s at full speed.

### Over Wi-Fi

A fourth way, with no cable: send `ripod.uf2` from Wi-Fi Sync's page.

1. Settings → Wi-Fi → Wi-Fi Sync, and open the address in a browser.
2. Under **Firmware**, choose `ripod.uf2`. The player checks it as it
   arrives and the page reports either "riPod 0.2.0 received" or why it
   was refused: not a UF2, not RP2350 firmware (an RP2040 or RISC-V
   build), not riPod firmware, blocks missing, too big, or no partition
   table yet.
3. Press **MENU** on the player. Songs that arrived are scanned first,
   then it asks "Install riPod 0.2.0? Now running 0.1.0, which is kept".
   **SELECT**
   installs it; **MENU** (or a minute without an answer) cancels and
   deletes the file.
4. Installing stops playback, Bluetooth and Wi-Fi, writes the new firmware
   into flash (about 20 s, with progress), reads it all back to check it,
   and restarts. After the restart the player says "Updated" or "Not
   updated".

**Going back.** The firmware that was running before an update is kept.
If the new one turns out to have a flaw, **Settings → Previous Firmware**
(it shows the kept version) asks "Go back to riPod 0.1.0?" and, on
SELECT, restarts into it in a second or two, exactly as it was. The
firmware you leave is kept in turn, so the same row switches forward
again. Settings, the library and pairings are on the card or in their
own flash sectors, so they stay as they are. If the two firmwares use
different library formats (`LIB_VERSION`), the library is rescanned after
the switch. Settings carry over both ways as long as new fields are only
ever added at the end of `settings_t`, as they have been so far.

There is room for two firmwares, so installing an update replaces the
kept one: the running firmware becomes the kept one and the old kept one
is gone. That is also true when the new firmware fails its trial run;
afterwards nothing is kept until the next successful update. The row
only appears when there is something to go back to.

On battery it refuses below 3.6 V (`FWU_MIN_MV`): "Charge the battery
first".

**Why this can't brick the player.** Flash holds two firmware
partitions, A and B (4 MB each, `pt.json`), and the player runs from one
of them. An update is written only into the other one, so the firmware
that is running is never touched. Every build is marked "try before you
buy" (TBYB, `PICO_CRT0_IMAGE_TYPE_TBYB=1`). After an update the RP2350's
bootrom runs the new image once, on trial, with a watchdog armed. The new
firmware confirms itself (`hal_firmware_confirm()`, which calls
`rom_explicit_buy()`) only after it has started up as far as the end
of the splash screen (display, card, settings and library loaded). If it crashes or hangs before that, the
watchdog (about 16 s) or the next restart goes back to the old image and
the screen says "riPod 0.2.0 didn't start".

Only one partition may hold a bootable image, or the bootrom would choose
between them by itself on an ordinary start. So after a confirmed update
or switch, the other image is **retired**: its first 4 KB sector (which
holds the IMAGE_DEF block the bootrom looks for) is copied to a stash
outside the partitions and then erased. The rest of the image is left in
place. Going back puts that sector back and restarts into the partition
with a flash-update boot. The stash records the partition, the image's
version (found by its identity string), and CRCs of the stashed sector
and of the partition's second sector, so it is never restored onto a
different image. Writing an update into the partition forgets it.

The bootrom also does this for a UF2 copied to the RP2350 drive and for
`picotool load -x` (which restarts with a flash-update boot): each goes
into the partition that isn't running and gets the same trial run.

**First-time setup.** Over-the-air updates need the partition table,
which is loaded once over USB: copy `pt.uf2` to the RP2350 drive, then
`ripod.uf2`. Until then, the Wi-Fi page refuses firmware with "Load
pt.uf2 over USB once first". Loading `pt.uf2` overwrites the start of
flash, so the firmware has to be copied again straight after it.
Settings, the library and Bluetooth pairings are kept.

**How it works.**

* `src/core/websync.c` takes `PUT /firmware` into `/.ripod/update.tmp`.
  When the upload is complete, `fwu_check()` (`src/core/fwupdate.c`)
  reads every 512-byte UF2 block. It checks the magic numbers, the family
  (`rp2350-arm-s` only; the build's extra `absolute` block for the
  RP2350-E10 workaround is skipped), that the block numbers are complete
  and in order and the addresses rise from 0x10000000, and that the image
  fits the partition. The image must also contain the string
  `riPod-fw-id:<version>` (`fw_id[]` in `fwupdate.c`; the checker keeps
  its search key with every byte plus one, so it doesn't find itself).
  A good file is renamed to `/.ripod/update.uf2` and the page gets 201
  with the version; a bad one is deleted and the page gets 400 with the
  reason.
* `fwu_install()` builds each 4 KB flash sector from its blocks (0xFF in
  gaps), erases and programs it with `fwflash_write()`, then compares
  every block with flash. Before restarting, the app writes
  `/.ripod/update.txt` (the new version) for the message after the restart.
* `src/target/fwflash.c` asks the bootrom where a UF2 would go
  (`rom_get_uf2_target_partition()`), which is always the partition that
  isn't running, and refuses if that is the running one or if there is no
  table. Writes go through `flash_safe_execute()`, which pauses core 1.
  `fwflash_boot()` calls `rom_reboot()` with
  `REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE`.
* The bootrom maps whichever partition runs at 0x10000000 (QMI address
  translation window 0). At startup, `fwflash_init()` points window 3
  (0x10C00000) straight at the top 4 MB of flash, so BTstack's pairing
  storage (12 KB just before the last sector) reads correctly from either
partition. The stash (two sectors 64 KB from the end) is read the same
way. Window
  2 (0x10800000) maps the spare partition, which is read back through the
  uncached alias.
* `fwflash_retire()`, `fwflash_previous()` and `fwflash_restore()` keep
  and bring back the previous image. `hal_firmware_confirm()` returns true
  after any flash-update boot that is now permanent (a bought trial, or a
  switch back, which isn't TBYB any more because it was bought before),
  and the app then retires the other partition (`fwu_keep_previous()`).
  Images restored this way don't need to be bought again.
* **⚠ verify on hardware:** the trial and its rollback (an image that
  never confirms), the buy, retiring and restoring, and BTstack pairings
  surviving a switch from A to B.

## Power, sleep and battery

* **Sleep** (hold ▶❙❙ for 2 s, or HOLD on at boot): `hal_power_off()`
  stops core 1, soft-mutes the DAC (`audio_shutdown()`), shuts the radio
  down, makes every peripheral pin high-impedance, turns the peripheral
  switch off (GP22 high) and puts the RP2350 into POWMAN state P1.7. The
  wheel's CLK (GP11) falling edge wakes it. Waking is a cold boot;
  `app_init()` restores the resume point. On the target `hal_power_off()`
  never returns; in the simulator it does, and the app shows its sleeping
  state instead.
* **Battery:** there is no fuel gauge. The voltage comes from GP43
  (ADC3 on the RP2350B, VBAT ÷ 3, filtered), `hal_battery_pct()` returns
  −1, and the UI estimates the percentage from the voltage.
* **USB present:** read from the radio's WL_GPIO2 with
  `cyw43_arch_gpio_get()`, cached for 250 ms, core 0 only. It reads false
  if the radio failed to start.
* **Charging:** the charger's STAT pin is wired to GP26 through a divider:
  `hal_charging()` is USB present and GP26 low. Building with
  `CHG_STAT_WIRED=0` falls back to USB present and battery below 4.15 V
  (with 50 mV hysteresis).

## Audio output (PCM5102A → TDA1308)

* **No control bus.** The PCM5102A detects the sample rate by itself and
  its PLL runs from BCLK (32 × fs), so there is no MCLK and no register
  setup. The firmware's only control is **XSMT** on GP21: high plays, low
  soft-mutes. The TDA1308 headphone amp has no control at all; it is
  powered from the switched rail.
* **Low rates:** to keep BCLK at 1 MHz or more, rates below `DAC_MIN_FS`
  (32 kHz) are sent at 2–4×: `audio_set_rate()` raises the I2S rate and
  `audio_buffer_put()` repeats each frame. `audio_buffer_frames()` tells
  the player to decode fewer frames per buffer to leave room.
  **⚠ verify** on hardware with an 8 kHz file; 16 kHz may also work.
* **Rate changes:** the player drains the ring first. If the output is
  unmuted, `audio_set_rate()` mutes the DAC, waits 10 ms for the ramp,
  retunes the PIO divider, waits 20 ms for the DAC's PLL to relock, and
  unmutes.
* **Threading:** XSMT is driven only from core 1: by `audio_set_rate()`
  from the player, and by `audio_task()` from core 1's loop to apply mute
  changes requested from either core (`audio_output_enable()`). Before
  sleep or a reboot, core 0 stops core 1 and calls `audio_shutdown()`,
  which mutes the DAC and waits for the ramp before the rail goes off.
* **Mute:** the DAC is soft-muted while paused or stopped and while
  audio goes to a Bluetooth headset.

## Bluetooth audio

**Builds, but not yet run on hardware.** The menu and AVRCP logic run in
the simulator.

The board's RM2 module (CYW43439) gives an A2DP source: the player streams
to Bluetooth headphones or speakers as SBC. If the radio fails to start,
`bt_available()` is false and the menu stays hidden.

* **Menu:** Settings → Bluetooth. Turn it on, choose *Search for Devices*
  (about 10 s; only audio devices are listed), then select a device to pair
  and connect. Select the connected device again to disconnect. Pairing
  uses "just works" or PIN 0000. Link keys live in the last two flash
  sectors; the last headset is saved in `settings.bin` and reconnected at
  boot and after wake.
* **Title bar:** a Bluetooth rune next to the battery icon shows the
  state: none while Bluetooth is off, grey while it is on with no
  headset, blinking blue while connecting, and blue when connected.
* **Routing:** while a headset is streaming, the I2S DMA plays silence and
  a 10 ms BTstack timer pulls PCM from the same audio ring
  (`audio_pull()` in `audio_i2s.c`), encodes SBC and sends it. The
  wired output is muted meanwhile. If the headset disconnects, playback
  pauses (like a phone) and audio returns to the DAC.
* **Sample rate:** a 44.1 ↔ 48 kHz track change suspends the stream,
  renegotiates the rate and restarts it.
* **Where it runs:** BTstack runs from the CYW43 async context (a
  low-priority interrupt on core 0, `pico_cyw43_arch_none`, which uses the
  threadsafe background context);
  the UI calls in under the same lock. A multicore critical section guards
  the audio ring. Saving link keys pauses core 1 briefly
  (`flash_safe_execute`), so pairing causes a short audio dropout.
* **Memory:** BTstack, the SBC encoder and the CYW43 driver are included
  in the static RAM figure below. Measure the free heap on hardware while
  playing a large Vorbis file.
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

## Wi-Fi

**Builds, and the menus, Wi-Fi Sync and DLNA run in the simulator (DLNA
against a local test server over real sockets), but the radio code has
not run on hardware.**

The RM2 module's CYW43439 does Wi-Fi as well as Bluetooth, in station
mode. WPA2 and WPA/WPA2 networks work; a WPA3-only network doesn't.

**Settings → Wi-Fi:**

| Row | Does |
|---|---|
| Wi-Fi | On/Off. Turning it on rejoins the saved network and searches. |
| Wi-Fi Sync | Upload music from a browser (below). |
| Search for Networks | Scans again (a few seconds); networks appear as they are found. |
| *networks* | Strongest first, with a padlock if secured. The joined network is listed first, with its state: Joining, Connected, Wrong Password, Not Found or Failed. |

Selecting an open network joins it. Selecting a secured one opens the
password screen; selecting the network you are on (or joining) leaves it.
The network and password are saved in `settings.bin`, and rejoined at
startup and after sleep while Wi-Fi is on. Sleep turns Wi-Fi off.

**Typing a password with the click wheel.** The wheel turns a ring of
characters: a–z, A–Z, 0–9, the ASCII symbols and space, then **Join** and
**Delete**. The selected entry is centred in a strip with its neighbours
either side.

| Input | Password screen |
|---|---|
| Spin | Move along the ring |
| Centre | Type the character (or Join / Delete) |
| ▶❙❙ | Delete the last character |
| ⏭ / ⏮ | Jump to the next / previous set: a, A, 1, #, then Join |
| MENU | Cancel |

Join needs 8 to 63 characters (a WPA2 passphrase). For the saved network
the screen starts with the saved password and the cursor on Join, so
retrying is one click.

**Title bar.** A Wi-Fi fan sits left of the Bluetooth rune: grey while
Wi-Fi is on, blinking blue while joining, blue when connected, and absent
when it's off. The title is centred between margins as wide as the
right-hand icons.

**wifi.txt.** A card with a `wifi.txt` in its root folder (network name
on line 1, password on line 2, no line 2 for an open network) sets Wi-Fi
up at startup: if it names a different network or password, it replaces
the saved one and turns Wi-Fi on. It's a way to set up from a computer.

### Wi-Fi Sync

Copies music to the card from a browser on the same network, with the
case closed. Settings → Wi-Fi → **Wi-Fi Sync** uses the network already
joined (if there is none, the screen says so). Like Disk Mode, it stops
playback and closes the library. The screen shows **http://ripod.local**
and the player's IP address. Open either in a browser, then add folders
or files, or drag them onto the page. Folders are kept: an album folder
lands as `Music/<folder>/…`. Press **MENU** on the player when done. If
anything arrived, the library is rescanned (this clears the resume point,
as Disk Mode does). Wi-Fi Sync also ends by itself after 10 minutes
without a transfer (`WIFI_IDLE_MS`). Wi-Fi stays on afterwards.

* **Speed:** roughly 0.5–1 MB/s, so an album takes about a minute. Use a
  card reader for the first big load.
* **Security:** while the screen is open, anyone on the same network can
  upload files into `Music/`. Nothing can be read, listed or deleted,
  and names that would leave `Music/` (`..`, hidden names, characters FAT
  doesn't allow) are refused. The Wi-Fi password is stored as plain text
  in `/.ripod/settings.bin` (and in `wifi.txt`, if you use one), so
  anyone with the card can read it.

**How it works.**

* `src/core/websync.c` is the HTTP server, with no network code, so the
  simulator runs it as is. `GET /` returns the upload page (HTML and
  JavaScript, about 3 KB, in `websync.c`). The page sends each file as
  `PUT /upload/<path>` with the raw file as the body. One request per
  connection, and every reply closes it. One upload at a time (the page
  sends files one after another); a second gets 503. A file whose
  connection drops before the end is deleted.
* Uploads are written in 16 KB pieces, so the card sees multi-sector
  writes. The 26 KB of connection and write buffers are allocated when
  Wi-Fi Sync starts and freed when it ends (`ws_begin()` / `ws_end()`).
* `src/target/wifi.c` scans (`cyw43_wifi_scan`, keeping each name once
  at its strongest), joins (`cyw43_arch_wifi_connect_async`, WPA2 mixed)
  and, while Wi-Fi Sync is open (`wifi_serve()`), listens on port 80 with
  lwIP's raw TCP API and announces `ripod.local` over mDNS. lwIP runs in
  the CYW43 background context, the same as BTstack
  (`pico_cyw43_arch_lwip_threadsafe_background`). Its callbacks only queue
  received data. `wifi_task()`, from the UI loop, passes the data to
  websync and acknowledges it with `tcp_recved()` only after it is
  written. The TCP window (4 segments, `src/target/net/lwipopts.h`)
  therefore holds the sender to the card's speed.

## Media servers (DLNA)

**Main menu → Media Servers** (shown while Wi-Fi is on) plays music from
a DLNA/UPnP media server on the network: MiniDLNA/ReadyMedia, Jellyfin,
Plex, Serviio, Universal Media Server, a NAS's built-in server, Windows
Media Player sharing and so on. The riPod is the client: it finds the
servers, browses their folders with the click wheel and streams songs.

* **Finding servers:** an SSDP `M-SEARCH` for ContentDirectory services,
  sent twice, listening for 3 s. Each reply's description is fetched for
  the server's name and its ContentDirectory control URL.
* **Browsing:** `Browse` (BrowseDirectChildren) in pages of 50. Each
  folder's listing is parsed as it arrives (SOAP envelope → escaped or
  CDATA `Result` → DIDL-Lite), so a big folder needs no more than a few
  KB of RAM. Entries are written as `track_t` records to
  `/.ripod/dlna/l<level>.bin`, one file per folder depth (up to 8 deep,
  3,000 entries per folder); the list views read them like the library.
  Songs the riPod can't decode (by their `protocolInfo` MIME type) and
  non-audio items are left out.
* **Playing:** selecting a song queues the folder's songs from that one
  (a queue file `/.ripod/dlna/q0.bin` or `q1.bin`, alternating so the
  player never reads one that is being rewritten). Shuffle and repeat
  work as for the library. Title, artist and album come from the
  server's metadata, as does the length if the decoder can't tell.
* **Streaming:** the decoders read through `stream.c`, which gives a card
  file and an `http://` URL the same interface. Over HTTP it reads ahead
  32 KB (`STREAM_RX_BUF`), seeks with a `Range` request (or by reading
  ahead for short hops), and fetches the last 16 KB in one request when a
  decoder looks at the end of the file (Tremor does, to find the length),
  so opening a stream takes one or two requests. `http.c` handles
  `Content-Length` and chunked bodies, byte ranges and redirects.
* **Where it runs:** browsing is blocking, on the UI side, with a
  progress screen. Streaming runs on core 1 in the player, through
  `net_*` in `hal.h`: lwIP TCP connections with a receive ring filled in
  the lwIP callback, which acknowledges data as it makes room, so the TCP
  window paces the server.
* **Not saved:** a DLNA queue isn't a resume point, so sleeping while
  streaming resumes nothing (the library resume point is kept).
* **Not implemented:** Search, album art, servers needing anything but
  HTTP, and IPv6. Bluetooth audio while streaming shares the radio and
  hasn't been tried on hardware.

## Simulator and tests

```sh
cd firmware/sim
make                     # headless build -> build/ipodsim
make fatsim              # FatFs + disk image build, plus mkimage -> build-fatfs/
make gui                 # interactive SDL2 window -> build/ipodsim-gui
./run_tests.sh /tmp/ipt  # needs sox, oggenc and ffmpeg (test card), python3 (DLNA)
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
  (rate switching), mono, WAV, MP3 (CBR, and mono VBR at 22.05 kHz) and
  FLAC;
* the decoders on their own (`test_codec.c`): each format's rate, length,
  decoded length, a seek to the middle, and its tags (ID3v2.4, UTF-16
  ID3v2.3, FLAC and Vorbis comments, folder fallback);
* the external merge sort with 4-record runs produces a database
  byte-identical to the single-run sort;
* the same playback through real FatFs and `vfs_fatfs.c` on **exFAT and
  FAT32** disk images;
* Settings → Update Firmware (`fw.script`): waiting, cancelling,
  connecting a computer, and picotool's bootloader and restart requests;
* firmware update over Wi-Fi (`fwup.script`, with UF2s from
  `tools/make_test_uf2.py`): RP2040, non-riPod and truncated files are
  refused with their reasons; a good one (with an E10 block, a gap, and
  its identity string split across two blocks) is accepted, the question
  appears, MENU cancels, then SELECT installs. The simulator keeps both
  partitions and the stash in a file (`SIM_FLASH`), so consecutive runs
  act as restarts. The test then installs a second image, checks that the
  first is kept, switches back and forward through Settings → Previous
  Firmware (`fwprev.script`), comparing CRC-32s with the original images
  each time, and runs an update whose trial fails (`SIM_TRIAL_FAIL=1`).
  A board without a partition table (`SIM_NO_PT=1`) refuses firmware.
  The real `ripod.uf2` also passes the simulator's check;
* the Bluetooth menu (on, search, connect, disconnect) against two
  simulated headsets (`bt.script`); the simulator always reports a radio;
* the splash screen read from `splash.txt`, at startup and wake (the
  scripted simulator saves the screen shown during each blocking delay of
  1 s or more as `splash_N.ppm`);
* Wi-Fi (`wifi.script`) against three simulated networks: turning it on,
  searching, typing a password with the wheel (too short is refused),
  joining; Wi-Fi Sync over that connection: the page, uploads into new
  folders (compared byte for byte with the source), unsafe names refused
  (`..`, `%2E%2E`, hidden, `:`), and the rescan that adds the new songs;
  then a wrong password, an open network, leaving, and Wi-Fi off;
* Media Servers (`dlna.script`) against `fake_dlna.py`, a small DLNA
  server on localhost, with Wi-Fi set up from `wifi.txt`. The simulator's
  `net_*` use real sockets, and its SSDP search goes to `SIM_SSDP`. The
  server uses a relative control URL, pages of 7, chunked replies, both
  escaped and CDATA results, an `&` in names, a non-audio item, a
  redirect and byte ranges. The test plays MP3, FLAC and Ogg streams,
  seeks in one, and checks the server's log for the paging, redirect and
  range requests;
* AVRCP (`avrcp.script`): headset buttons, absolute volume both ways, and
  the track and play status reported to the headset.

`sim/build-fatfs/mkimage card.img 1024 ~/Music` builds an exFAT (or
`fat32`) image with the firmware's own FatFs build. It is handy for
preparing a card with `dd`.

## Diagnostics

Without a serial adapter, the log is on the RIPOD-FW drive as
`LOG.TXT`. `diag.c` copies everything printed (both cores) into an 8 KB
ring in RAM that startup doesn't clear, so it survives a restart, though
not a power cut or the bootloader. Each start adds a `--- start N ---`
line, noting a watchdog restart. The computer caches the file: eject
and reconnect to see newer lines.

Core 0 counts beats from its main loop and from its long waits (card,
flash, display, network). If none come for 20 s, core 1 rings a
doorbell interrupt on core 0, which logs the address it interrupted and
restarts the board; a HardFault on either core is logged and restarted
the same way. A stuck player therefore comes back on its own, with the
RIPOD-FW drive, instead of needing BOOT. Restarts arm the hardware
watchdog (5 s) as well, because they stop core 1 first. Look up the
addresses with the matching build:

```
*** core 0 stuck for 20 s: pc 10017b64 lr 10017b5d
$ arm-none-eabi-addr2line -fpe build/ripod.elf 10017b64 10017b5d
```

## Runtime architecture

```
core 0 (UI)                                  core 1 (audio)
──────────────────────────────               ───────────────────────────
app_tick() every 0.5 ms                       player_task() loop, WFE-paced
  wheel_poll() ← PIO2 FIFO                      commands ← SPSC ring (16)
  input_feed() → events                         codec_read() → Tremor
  ui_event() → player_*() ──commands──►         volume → audio_buffer_put()
  ui_tick() → render → lcd_update()             DMA IRQ → PIO0 I2S
  bt (BTstack, CYW43 background IRQ)            audio_task() → DAC XSMT
  ◄──── player_get_info() (seqlock snapshot) ── info: track, pos, state
  usb_task() (disk mode, RIPOD-FW)              diag_watch() (core 0 alive?)
Both cores use FatFs. Volume access is serialised by FF_FS_REENTRANT mutexes,
and each core has its own file handles (lib_handle_t).
```

* **Audio buffering:** 8 × 1024-frame buffers (186 ms at 44.1 kHz). This
  absorbs SD latency while the UI reads the library. When the ring is
  empty or paused, the DMA plays a silence buffer so BCLK keeps running
  (the DAC's PLL stays locked, no pops).
* **Sample-rate changes** wait for the ring to drain, then retune the PIO
  clock divider, with the DAC muted while its PLL relocks. Tracks at the same rate
  play gaplessly.
* **Elapsed time** = decoded frames − frames still queued. This keeps
  Now Playing in sync with what you hear.

## Music library database

The first boot (or Settings → Rescan Library, or a write from USB disk
mode) walks the card. It indexes `.mp3`, `.flac`, `.ogg`, `.oga` and
`.wav` files and writes `/.ripod/`:

| File | Content |
|---|---|
| `tracks.bin` | 512-byte `track_t` per song (one SD sector): path, title, artist, album, album artist, genre, track/disc/year, duration, codec |
| `idx_title/artist/album/genre.bin` | `uint16` track ids in sort order |
| `grp_artist/artalb/album/genre.bin` | `group_t` ranges into an index (name, start, count, sub-groups) |
| `lib.bin` | header with counts |
| `settings.bin` | settings + resume point |

* **Tags:** Vorbis comments (Ogg and FLAC) and ID3 are parsed as a
  stream, keeping only the first 160 bytes of each field. Multi-megabyte
  embedded cover art is skipped, not loaded. ID3v2.2–2.4 (Latin-1, UTF-16
  and UTF-8 text) is read, then ID3v1 fills any gaps. Duration comes from
  the last Ogg page's granule position, FLAC's STREAMINFO, or an MP3's
  Xing/Info or VBRI header (else its size and bit rate). Missing tags
  fall back to `Artist/Album/NN Title.ogg` folder names.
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

## Memory budget (RP2350B, 520 KB SRAM)

The linked firmware uses about 345 KB of static RAM (framebuffer, audio
ring, both stacks, BTstack, CYW43 and lwIP buffers), which leaves about
180 KB of heap for the decoder, streaming and the library scan. The 8 MB
PSRAM is not used yet; it is the obvious place for bigger stream buffers.

| Item | Size |
|---|---|
| Framebuffer, 320×240 RGB565 | 150 KB |
| Audio ring | 32 KB |
| Core 1 stack (Tremor uses `alloca`) | 48 KB |
| Core 0 stack | 16 KB |
| Decoder heap per open file | Vorbis (Tremor) typically 60–200 KB; MP3 ≈25 KB; FLAC ≈40 KB for CD audio (blocks of 4,096) |
| Streaming a DLNA song (heap) | 32 KB read-ahead + 0.5 KB, and 16 KB briefly while it opens |
| Browsing a DLNA folder (heap) | ≈3 KB parser + 8 KB receive buffer |
| Library scan (only while playback is stopped) | 128 KB sort chunk + ≈20 KB |
| lwIP: receive pool, heap, connections | ≈30 KB |
| Wi-Fi Sync buffers (heap, only while it runs) | ≈26 KB |
| Firmware install (heap, only while it runs) | 4 KB sector + 0.5 KB block |
| RIPOD-FW drive (static) | 4 KB sector + 2.2 KB block maps + 1 KB info |
| Log ring, `LOG.TXT` (static, not cleared at startup) | 8 KB |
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
* a missing or blank file gives `FW_NAME` ("riPod").

The library folder was renamed from `/.ipodmicro` to `/.ribanpod`, then
to `/.ripod`, along with the rebrands. At boot, `app_init()` renames an old
folder if there is no new one, so settings and the library database carry
over.

## Not implemented yet / ideas

* Opus: add a codec in `codec.c` (libopus fixed-point is embeddable).
* DLNA: Search, album art, and the server's own sort orders.
* Playlists (`.m3u`), On-The-Go playlist, ratings, album art.
* Incremental rescans: compare file sizes and dates instead of a full walk.
* Pause on headphone unplug (wire the jack's detect switch to spare GP27).
* Use the 8 MB PSRAM for a larger audio buffer, the library sort chunk or
  album art.
* RP2350 low-power states while playing: lower the clock to about 48 MHz
  when the decoder is well ahead.
