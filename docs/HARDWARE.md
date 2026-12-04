# riPod hardware design

A replacement brain for an iPod Click Wheel (4th generation, model A1059,
2004). It is built from off-the-shelf modules wired by hand, with no custom
PCB:

* a **Pimoroni Pico LiPo 2 XL W** (RP2350B, Bluetooth, USB-C, LiPo
  charging), the only microcontroller board;
* a new **405080 LiPo** battery on the metal back;
* a **TLV320DAC3100** DAC/headphone-amp breakout, a **microSD** breakout and
  a new **2.0" ST7789V IPS** panel;
* **FPC adapter boards** that break out the flex cables (display, click
  wheel, hold/headphone) to solderable pads;
* a small perfboard with a few discrete parts (switches and pull-ups).

It reuses the enclosure, click wheel, hold switch and headphone jack. The
original logic board, hard drive, LCD and battery are not used. The full
parts list is in **[BOM.md](BOM.md)**.

> **Status.** This is a design, not a validated build. The firmware builds
> for the board (Pico SDK 2.2.0) and its portable parts run in the desktop
> simulator, but nothing has run on hardware yet. Facts about the A1059
> that have to be measured on your unit are marked **⚠ verify**.

---

## 1. Key decisions

| Area | Choice | Why |
|---|---|---|
| Controller | **Pimoroni Pico LiPo 2 XL W** (PIM776): RP2350B, 16 MB flash, 8 MB PSRAM, RM2 radio (CYW43439), USB-C, MCP73831 charger, battery protection, 3V3 LDO (600 mA). 77 × 21 mm. | One board covers the MCU, USB, charging, battery protection and Bluetooth. The RP2350's PIO decodes the click wheel and generates I2S with no CPU load. It has two cores (UI and audio) and enough RAM for a framebuffer and an Ogg Vorbis decoder. |
| Battery | **405080 LiPo**, 3.7 V, about 2000 mAh, protected, JST-PH 2-pin | 4.0 × 50 × 80 mm. It lies flat on the metal back shell under the boards. It has more than twice the capacity of the original cell. |
| Storage | microSD (SDXC 64 GB) in SPI mode, FAT32 or **exFAT**, on a 3.3 V breakout | FatFs reads both. SPI at 25 MHz gives about 2.5 MB/s, roughly 60× the data rate of a 320 kbps Vorbis stream. |
| Display | **2.0" 320×240 ST7789V IPS TFT**, bare panel on an FPC adapter | The original LCD is not used. The 2.0" 4:3 TFT is 40.6 × 30.5 mm active, and the 4G's 2.0" window is about 39.7 × 31.8 mm, so it is close to a drop-in. |
| Audio | **TLV320DAC3100** (Adafruit 6309 breakout): I2S DAC with a headphone driver | One breakout replaces the earlier DAC + amp pair. Its PLL runs from the I2S bit clock, so no MCLK is needed. It is set up over I2C. Volume is digital, 32 steps of 1.5 dB. |
| Power off | **RP2350 deep sleep** (POWMAN P1.7), woken by the click wheel | The board's own latch can only be toggled by its power button. Firmware "off" is deep sleep instead: 3V3 stays up for the wheel, and the display, card and DAC are switched off by one P-MOSFET. Touching the wheel wakes the player, as on the original. |
| USB | The board's USB-C, in the dock opening | Charging, UF2 flashing, and "disk mode" (the SD card appears to a computer as USB mass storage). USB is full-speed only (about 1 MB/s), so use a card reader for the first 64 GB load. |
| Flex cables | **FPC-to-DIP adapter boards** | The panel, click wheel and hold/jack flexes plug into ZIF sockets on small adapters with 2.54 mm pads. This avoids soldering to fine-pitch flex. |

## 2. Block diagram

```mermaid
flowchart LR
  USB[USB-C on the board] --> CHG[MCP73831 charger<br/>+ protection<br/>on the board]
  BAT[(405080 LiPo<br/>3.7 V ~2000 mAh)] <--> CHG
  CHG -- VSYS --> LDO[AP7366 3V3 LDO<br/>on the board]
  LDO -- 3V3 always on --> MCU[RP2350B<br/>Pico LiPo 2 XL W]
  LDO -- 3V3 always on --> WHEEL[Click wheel<br/>original]
  LDO --> SW[P-MOSFET switch<br/>GP22]
  SW -- 3V3_SW --> LCD[2.0in ST7789V TFT<br/>FPC adapter]
  SW -- 3V3_SW --> SD[microSD breakout]
  SW -- 3V3_SW --> DAC[TLV320DAC3100<br/>breakout]
  WHEEL -- CLK/DATA, CLK = wake --> MCU
  MCU -- SPI0 --> LCD
  MCU -- SPI1 --> SD
  MCU -- I2S PIO + I2C0 --> DAC --> JACK[3.5 mm jack<br/>original flex]
  MCU -- USB FS --> USB
  MCU <-- RM2 --> BT((Bluetooth<br/>headphones))
  HOLD[Hold switch<br/>original] --> MCU
  MCU -- PWM --> PIEZO[Piezo clicker]
  MCU -- PWM --> BL[Backlight<br/>N-MOSFET]
```

## 3. What is reused from the A1059

| Part | Reused? | Notes |
|---|---|---|
| Front and back shells, screws | **Yes** | The battery sits on the back shell; the boards sit above it (§8). |
| Click wheel and its flex | **Yes** | Its flex plugs into an FPC adapter (§5.5). |
| Hold switch + headphone jack flex | **Yes** | These are passive contacts. The flex plugs into an FPC adapter (§5.9). |
| Piezo clicker | Optional | It sits on the old logic board. Transplant it or use a new 12 mm piezo. |
| LCD | **No** | Replaced by the 2.0" ST7789V TFT behind the original window. |
| Battery | **No** | Replaced by the 405080 LiPo. |
| Logic board, hard drive, dock connector | **No** | Replaced by the Pico LiPo 2 XL W, microSD and the board's USB-C. |

## 4. Pin map (Pico LiPo 2 XL W)

The firmware's `src/target/board.h` is authoritative. Pins are named by
GPIO; see Pimoroni's pinout diagram for header positions. Solder wires
straight to the board's pads (no header pins) to keep it flat.

| GPIO | Function | Goes to |
|---|---|---|
| 0 / 1 | UART0 TX / RX | Debug console, 115200 8N1. Leave as test wires. |
| 2 | LCD SCK (SPI0) | TFT adapter: SCL/SCK. 62.5 MHz |
| 3 | LCD MOSI (SPI0) | TFT adapter: SDA/MOSI |
| 4 | I2C0 SDA | TLV320 breakout: SDA (also on the board's Qw/ST socket) |
| 5 | I2C0 SCL | TLV320 breakout: SCL |
| 6 | LCD D/C | TFT adapter: RS / DC |
| 7 | LCD CS | TFT adapter: CS |
| 8 | LCD RESET | TFT adapter: RESET |
| 9 | LCD backlight PWM | Interface board: backlight N-MOSFET gate (PWM4B, ~25 kHz) |
| 10 | WHEEL DATA | Wheel adapter. PIO2. DATA and CLK must be consecutive pins. |
| 11 | WHEEL CLK | Wheel adapter. Also the deep-sleep wake source. |
| 12 | SD MISO (SPI1 RX) | microSD breakout: DO |
| 13 | SD CS | microSD breakout: CS |
| 14 | SD SCK (SPI1 SCK) | microSD breakout: CLK. 400 kHz during init, then 25 MHz |
| 15 | SD MOSI (SPI1 TX) | microSD breakout: DI |
| 16 | HOLD | Hold/jack adapter: hold switch to GND, internal pull-up (**⚠ verify** polarity) |
| 17 | PIEZO | Interface board: NPN base (PWM0B, 4 kHz tick) |
| 18 | I2S DIN | TLV320 breakout: DIN |
| 19 | I2S BCLK | TLV320 breakout: BCK. BCLK and LRCK must be consecutive pins. |
| 20 | I2S LRCK | TLV320 breakout: WSEL |
| 21 | CODEC RESET | TLV320 breakout: RST (active low) |
| 22 | PERIPH_EN_N | Interface board: peripheral P-MOSFET gate (low = on) |
| 26 | spare | Suggested for the headphone jack's detect switch (not used yet) |
| 27, 28, 31–39, 44–46 | spare | |

Used inside the board, not available: **GP23, 24, 25, 29** (RM2 radio),
**GP30** (BOOT button), **GP43** (battery sense, VBAT ÷ 3), **GP47**
(PSRAM chip select). The user LED and VBUS sense are on the radio's
WL_GPIO0 and WL_GPIO2, so the firmware reads VBUS through the CYW43
driver. The charger's STAT output only drives the board's red LED; the
firmware infers "charging" from VBUS and the battery voltage.

Power pads used: **3V3** (always on; feeds the wheel and the interface
board) and **GND**. VBUS and VSYS aren't needed. Leave **3V3_EN**
unconnected.

## 5. Circuit design

### 5.1 The controller board

* Flash new firmware over USB-C: hold **BOOT** and switch the board off
  and on with its **POWER** button (or tap RESET), then copy
  `ripod.uf2` to the drive that appears.
* **Cut the power-LED trace** on the back of the board (marked with an LED
  symbol). The white LED runs from 3V3 through 2 kΩ and would draw about
  0.25 mA all the time, including while the player sleeps.
* Do not fit header pins. Solder 30 AWG silicone or 0.1 mm enamelled wire
  directly into the pads.
* The PSRAM (GP47) is not used. Leave the "PSRAM Cut" and "BtS Cut" traces
  intact.

### 5.2 Battery, charging and sleep

All of the power path is on the Pico LiPo 2 XL W:

| Block | On the board | Notes |
|---|---|---|
| Charger | MCP73831, about 215 mA (R18 = 4.7 kΩ on PROG) | Charges whenever USB is plugged in, awake or asleep. A 2000 mAh cell takes about 10 h from empty. Optional: change R18 to 2.0 kΩ for about 500 mA (about 4.5 h); only with a charger that supplies 500 mA or more. |
| Protection | XB6096I2S | Over-discharge, over-charge and over-current. Up to 800 mA load (more with the "+1A Mode" trace, which this build doesn't need). |
| Master switch | POWER button → 74LVC1G74 toggle latch → battery FETs | On by default when the battery is connected. It is only reachable with the case open, so use it as a storage/shipping switch and leave it on. |
| 3V3 | AP7366 LDO, 600 mA | Always on while the latch is on. |
| Battery sense | VBAT → 1.5 MΩ / 750 kΩ → GP43 (ADC3), switched off with 3V3 | `VBAT_DIVIDER 3` in `board.h`. |
| VBUS sense | VBUS → 5.1 k / 5.1 k → radio WL_GPIO2 | Read through the CYW43 driver while awake. |

**Sleep ("off").** Holding ▶❙❙ for 2 s saves the resume point and calls
`hal_power_off()`. It:

1. stops the audio core and powers the TLV320's headphone drivers down;
2. shuts down the radio (WL_ON low);
3. makes every pin that goes to the switched peripherals high-impedance,
   then turns **PERIPH_EN_N** high: the display logic, microSD card and DAC
   lose power;
4. puts the RP2350 into POWMAN state **P1.7** (only the always-on domain
   powered), with a wake-up on the falling edge of **WHEEL CLK**.

The 3V3 rail stays up, so the click wheel stays powered and can wake the
player. A wake-up is a cold boot; the firmware restores the resume point.
If HOLD is on at boot, the firmware goes straight back to sleep, as on the
original.

* **⚠ verify:** the wheel's CLK idles high and pulses low when the wheel
  is touched or pressed. If your capture (§7.1) shows otherwise, change
  the edge in `sleep_until_wheel()` (`hal_rp2350.c`).
* **⚠ verify:** measure the sleep current. The estimate is in §10.

### 5.3 Interface board (switches and pull-ups)

A small piece of perfboard (about 25 × 20 mm), or SOT-23-to-DIP adapters,
holds the few discrete parts. All parts are in the BOM.

```
3V3 (always on) ──┬──────────────────────────────┬──────── 47k ── WHEEL CLK  (GP11)
                  │                              ├──────── 47k ── WHEEL DATA (GP10)
                  │                              └── 1 µF ── GND   (at wheel VCC)
                  │
                  │   Q1 DMG2305UX (P-MOSFET)
                  └── S ─┬─ D ──┬──► 3V3_SW: TFT VCC/IOVCC, microSD VCC, TLV320 VIN
                         │      └── 10 µF ── GND
            100k G-S ────┤
        GP22 ── 100 Ω ── G         (GP22 low = on; pull-up keeps it off while asleep)

3V3 ── R_BL ── TFT LEDA ...LEDs... TFT LEDK ── D  Q2 DMG2302U (N-MOSFET)
                                                 S ── GND
                              GP9 ── 100 Ω ── G ── 100k ── GND

3V3 ──┬── piezo ──┬── C  Q3 MMBT3904 (NPN)
      └── 1k ─────┘    E ── GND
             GP17 ── 1k ── B
```

* **Q1** passes at most about 150 mA (card writes are the peaks). Any logic-
  level P-MOSFET with Vgs(th) under 1.5 V works.
* **R_BL** sets the backlight current. The panel's LEDs (usually 3–4 in
  parallel, Vf about 3.0 V) run from 3V3, so the resistor is small: start
  with 10 Ω, measure the current, and reduce it until you reach the
  panel's rated current (usually 40–80 mA total). Never go above the
  datasheet value. The firmware PWMs the gate for brightness.
* **Q3** and the piezo are only needed for the clicker (§5.8).

### 5.4 Audio

```
RP2350 ─ I2S (GP18-20) ─► TLV320DAC3100 ─ HPL/HPR ─► 3.5 mm jack (original flex)
       ─ I2C0 (GP4/5)  ─►   addr 0x18
       ─ GP21          ─►   RST
```

* The codec's PLL runs from BCLK (32 × fs, 16-bit I2S); MCLK is not
  connected. The firmware computes PLL and divider settings for each
  sample rate (`codec_tlv320_clk.h`). The PLL needs BCLK ≥ 512 kHz, so
  8–12 kHz files are sent at 2× with each frame repeated.
* The headphone path: DAC → mixer → analog volume (0 dB) → HPL/HPR
  drivers, common mode 1.65 V, muted while not playing. The drivers are
  powered down before sleep.
* Wire the breakout's **HPL** and **HPR** pads to the jack's tip and ring,
  and its **GND** to the sleeve (**⚠ verify** with a plug inserted, §7.2).
  The breakout's own 3.5 mm jack, speaker amp, MIC/BIAS and MCK are unused.
* Power the breakout's VIN from **3V3_SW**. The speaker amp would need
  5 V, but it isn't used.
* Output level: `CODEC_DAC_HALF_DB` and `CODEC_HP_GAIN_DB` in
  `codec_tlv320.c` (both 0 dB by default). Lower the DAC gain if full
  volume is too loud on sensitive in-ear headphones.
* While a Bluetooth headset is connected, the codec is muted and audio
  goes over the radio instead.

### 5.5 Click wheel interface

The A1059 wheel is a capacitive ring with five dome switches and its own
controller. It talks to the host over a 2-wire synchronous serial link
(clock + data, with the wheel as master). Rockbox's `button-clickwheel.c`
decodes the 32-bit packets as:

| Bits | Meaning |
|---|---|
| 7..0 | `0x1A` (packet type) |
| 8 | SELECT (centre) |
| 9 | RIGHT (⏭) |
| 10 | LEFT (⏮) |
| 11 | PLAY/PAUSE |
| 12 | MENU |
| 22..16 | ring position, 0..95 |
| 30 | finger on ring |
| 31 | 1 |

Hardware:

* The wheel's flex plugs into an **FPC adapter board** that matches its
  pitch and pin count (**⚠ verify**: measure them, §7.1). Universal
  0.5 mm / 1.0 mm FPC-to-DIP adapters come in most pin counts.
* Wheel VCC: **3V3**, always on (**⚠ verify** the voltage on a powered
  original board; the 4G logic runs at 3.3 V). Put the 1 µF capacitor on
  the interface board close to the adapter.
* CLK → GP11, DATA → GP10, each with a 47 kΩ pull-up to 3V3.
* The firmware samples DATA on the rising CLK edge, LSB first. Both are
  build options (`WHEEL_SAMPLE_FALLING`, `WHEEL_INVERT`) in case your
  capture differs. Packets that fail validation trigger a resync on the
  next idle gap.

### 5.6 Display

**2.0" 240×320 ST7789V IPS**, bare panel with a plug-in FPC tail, plugged
into an **FPC adapter board** that matches the tail's pitch and pin count.

* Choose a panel whose FPC tail is SPI ("4-line serial") with a D/C pin,
  and get its pinout. If the panel has IM0–IM3 pins, strap them for 4-line
  SPI as its datasheet says.
* Wiring: SCL/SCK → GP2, SDA/MOSI → GP3, RS/DC → GP6, CS → GP7,
  RESET → GP8, VCC/IOVCC → 3V3_SW, GND → GND, LEDA → R_BL,
  LEDK → Q2 drain (§5.3).
* SPI0 at 62.5 MHz, mode 3. Pixels are RGB565, sent by DMA straight from
  the framebuffer. A full frame takes about 20 ms.
* Orientation is set with `LCD_MADCTL`, colour inversion with
  `LCD_INVERT`.
* Mount the panel behind the original window with a 3D-printed or
  foam-tape frame. The active area is 40.6 × 30.5 mm (4:3). The original
  5:4 window is about 39.7 × 31.8 mm (2.0" diagonal), so trim or mask
  about 0.5 mm on each side. **⚠ verify** with calipers.

### 5.7 microSD

* Use a **3.3 V-only** microSD breakout with no regulator or level shifter
  (they waste power and are not needed). Power it from 3V3_SW.
* Wiring: CLK → GP14, DI/CMD → GP15, DO/DAT0 → GP12, CS/DAT3 → GP13.
* The card needs pull-ups on CS, DO, DAT1 and DAT2. If the breakout does
  not have them, add 47 kΩ to 3V3_SW. Put 10 µF + 100 nF at the breakout.
* The card sits inside the case. Load music through USB disk mode, or
  open the case and use a card reader for the first big transfer.

### 5.8 Clicker

12 mm piezo disc driven by an NPN (MMBT3904) from GP17, with a 1 kΩ base
resistor and a 1 kΩ resistor across the piezo (§5.3). The firmware plays a
1.5 ms 4 kHz burst per scroll step (Settings → Clicker turns it off). The
original piezo can be transplanted from the old logic board.

### 5.9 Hold switch and headphone jack

The hold/jack flex plugs into its own **FPC adapter board**:

* Hold switch: one side to GND, the other to GP16 (internal pull-up). Set
  `HOLD_ACTIVE_LOW` to match.
* Jack: tip (L) → TLV320 HPL, ring (R) → HPR, sleeve → GND at the
  TLV320 breakout. A detect contact, if present, can go to spare GP26.

## 6. Bill of materials

See **[BOM.md](BOM.md)**.

## 7. Reverse-engineering the A1059 parts

**Capture first, desolder later.** Most dead 4G iPods have a failed hard
drive, not a failed logic board. If yours still shows the Apple logo, the
folder icon or the "sad iPod", its wheel is working, and that is the only
easy chance to record exactly how the original board drives it.

You need a multimeter, a cheap 8-channel 24 MHz logic analyser
(sigrok/PulseView), fine wire (0.1 mm enamelled) and a microscope or loupe.

### 7.1 Click wheel flex

1. Photograph both sides of the flex and connector. Count pins and measure
   the pitch: this picks the FPC adapter board.
2. With the iPod unpowered, use continuity mode to find GND: the pins
   that connect to the wheel PCB's large copper areas or shield.
3. Power the iPod (battery or dock). Measure each pin against GND. The
   steady 3.0–3.3 V pin is VCC.
4. Tack wires onto the remaining pins and record them with the logic
   analyser at ≥4 MHz while you touch, spin and press the wheel. The pin
   with regular bursts is CLK and the pin that varies is DATA. In
   PulseView, add a "SPI" decoder (CLK + MOSI = DATA, LSB first, 32-bit
   words). Check that the words match the table in §5.5. Note which edge
   DATA is stable on, the idle level of CLK (the sleep wake-up uses its
   falling edge), and whether the host ever drives a line.
5. Record the CLK frequency and the gap between packets. The firmware
   resyncs on a 300 µs gap; adjust `wait_idle_gap()` if needed.
6. Measure the wheel's idle current (it sets the sleep drain, §10).
7. On the new hardware, build with `-DWHEEL_DEBUG=1` to print raw words
   on the UART.

If the original board is dead, power only the wheel from a bench supply
at 3.3 V through a 100 Ω resistor (current-limited to 20 mA) once you know
GND and VCC from step 2 and from the controller IC's datasheet pinout. Then
capture as in step 4.

### 7.2 Hold switch and headphone jack flex

This flex is passive (jack contacts, the hold switch, and possibly the
remote-connector contacts). Use the multimeter only:

* Hold switch: find the pin pair whose continuity changes when you slide
  HOLD.
* Jack: find tip (L), ring (R) and sleeve (GND) by continuity with a plug
  inserted, and a detect switch if there is one.
* Count the pins and measure the pitch to pick its FPC adapter.

## 8. Mechanical layout and assembly

The stack, from the back of the case to the front:

1. **Metal back shell**, lined with Kapton tape.
2. **405080 LiPo** (4.0 × 50 × 80 mm), long side along the case, held with
   thin double-sided foam tape (not a hard adhesive, so the cell can be
   removed and has room to swell). Route its lead toward the top of the
   case.
3. **Insulating sheet** (0.1–0.2 mm Kapton or fish paper) over the
   battery.
4. **Boards**, laid flat side by side and fixed with foam tape:
   * the **Pico LiPo 2 XL W** along the length of the case with its
     **USB-C at the bottom edge**, lined up with the old 30-pin dock
     opening. Its JST battery socket then faces the top.
   * the **TLV320 breakout** near the top edge, close to the headphone
     jack;
   * the **microSD breakout** and the **interface board** in the remaining
     space;
   * the three **FPC adapter boards** next to where each flex arrives:
     the wheel's and the display's from the front shell, the hold/jack
     flex at the top.
5. **Front shell**: TFT behind the window in its frame, click wheel.

Notes:

* **⚠ verify** the internal height with calipers. The 40 GB A1059 is
  about 21 mm thick and the 20 GB about 16 mm. The board is 9.9 mm tall
  including the USB-C socket, buttons and JST socket.
* USB-C: a small 3D-printed insert in the dock opening holds the board's
  USB-C socket flush with the case.
* Check the **battery polarity** against the + and − marks next to the
  board's JST socket before plugging it in. Many 405080 cells are sold
  with the opposite polarity, so you may need to swap the crimp pins.
* Keep the battery lead and the flexes away from sharp shell edges. Keep
  the headphone wiring short and away from the SD and backlight wires.
* Don't place anything where it can press the board's POWER button when
  the case closes.

## 9. Bring-up

Build on the bench before fitting anything in the case. Power the board
from USB-C and the battery.

| Step | Check |
|---|---|
| 1. **UART banner** | Flash `ripod.uf2`. "riPod boot" appears on GP0 at 115200. |
| 2. **Display** | White boot screen, then the splash, then "No card" or the menu. If the image is mirrored or rotated, adjust `LCD_MADCTL`. |
| 3. **SD** | Insert a card formatted exFAT or FAT32 with music. "Updating Library" runs, then the menu appears. |
| 4. **Wheel** | Build with `-DWHEEL_DEBUG=1` and check the packet words on the UART. Fix the edge or scroll direction with `WHEEL_SAMPLE_FALLING` or `WHEEL_INVERT`. |
| 5. **Audio** | Play a song. "codec: no TLV320DAC3100" on the UART means I2C wiring or RST. Left and right swapped means the BCLK/LRCK order is wrong. |
| 6. **USB disk mode** | Plug into a computer. "Disk Mode" appears and the card mounts. |
| 7. **Bluetooth** | Settings → Bluetooth → Search, then connect a headset. |
| 8. **Sleep** | Hold ▶❙❙ for 2 s. The screen goes off. Touch the wheel: the player boots and resumes. Measure the sleep current with the battery in series with a meter. |

## 10. Power budget (estimates, to be measured)

| State | Estimate |
|---|---|
| Playing, screen off (RP2350 both cores ≈30 mA, SD ≈10 mA avg, TLV320 + headphones ≈10–15 mA, LDO and board ≈1 mA) | ≈55–65 mA |
| Playing, backlight 60 % | ≈100–120 mA |
| Bluetooth streaming, screen off | add ≈20–40 mA for the radio |
| Sleep (RP2350 P1.7, LDO, flash and PSRAM standby, wheel idle; power LED cut) | ≈0.1–0.3 mA + wheel idle current |

With a 2000 mAh cell that is roughly **30 h** of playback with the screen
off, and months of standby.

## 11. Open risks

| Risk | Mitigation |
|---|---|
| Wheel protocol details (edge, voltage, whether the host must poll, CLK idle level) differ from the Rockbox-derived description | Capture first (§7.1). The PIO program, decoder and wake edge are small and easy to adapt. |
| The wheel's or hold/jack flex doesn't fit any off-the-shelf FPC adapter | Transplant the matching connector from the old logic board onto an adapter of the same pitch, or solder the flex to a 0.5 mm breakout with fine wire. |
| TLV320 register setup (written from the datasheet and Adafruit's drivers) needs adjusting | All of it is in `codec_tlv320.c`. Read registers back over I2C while debugging. |
| TFT doesn't sit flush behind the window | Laser-cut or 3D-printed spacer. Choose a panel with a thin FPC exit. |
| The stack is too tall for a 20 GB (16 mm) case | Use the 40 GB back shell, or a thinner battery (e.g. 305080). |
| exFAT and Microsoft licensing | FatFs's exFAT is fine for personal use. For distribution, consider FAT32-only (format the 64 GB card FAT32 with a tool, or `mkimage ... fat32`). |
