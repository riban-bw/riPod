# riPod hardware design

A replacement brain for an iPod Click Wheel (4th generation, model A1059,
2004). It is built from off-the-shelf modules wired by hand, with no custom
PCB:

* a **Pimoroni Pico LiPo 2 XL W** (RP2350B, Bluetooth, USB-C, LiPo
  charging), the only microcontroller board;
* a new **801860 LiPo** battery on the metal back, beside the boards;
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
| Battery | **801860 LiPo**, 3.7 V, about 1000 mAh, protected. Charged at ≈500 mA (one resistor changed), monitored by a **MAX17048 fuel gauge** and the charger's STAT pin | 8.0 × 18 × 60 mm. It lies on the metal back shell beside the Pico board, not under it, so the boards get the full 14 mm height and keep their connectors (§8.1). A thin 405080 (≈2000 mAh) under the boards is the alternative for twice the battery life (§8.1, layout B). |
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
  BAT[(801860 LiPo<br/>3.7 V ~1000 mAh)] <--> CHG
  BAT --> GAUGE[MAX17048<br/>fuel gauge]
  GAUGE -- I2C1 --> MCU
  CHG -- STAT --> MCU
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
| Front and back shells, screws | **Yes** | The battery and the boards sit side by side on the back shell (§8). |
| Click wheel and its flex | **Yes** | Its flex plugs into an FPC adapter (§5.5). |
| Hold switch + headphone jack flex | **Yes** | These are passive contacts. The flex plugs into an FPC adapter (§5.9). |
| Piezo clicker | Optional | It sits on the old logic board. Transplant it or use a new 12 mm piezo. |
| LCD | **No** | Replaced by the 2.0" ST7789V TFT behind the original window. |
| Battery | **No** | Replaced by the 801860 LiPo. |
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
| 26 | CHG_STAT | Interface board: charger STAT through a 12k / 20k divider (low = charging) |
| 34 | I2C1 SDA | Fuel gauge: SDA |
| 35 | I2C1 SCL | Fuel gauge: SCL |
| 27 | spare | Suggested for the headphone jack's detect switch (not used yet) |
| 28, 31–33, 36–39, 44–46 | spare | |

Used inside the board, not available: **GP23, 24, 25, 29** (RM2 radio),
**GP30** (BOOT button), **GP43** (battery sense, VBAT ÷ 3), **GP47**
(PSRAM chip select). The user LED and VBUS sense are on the radio's
WL_GPIO0 and WL_GPIO2, so the firmware reads VBUS through the CYW43
driver. The charger's STAT output only drives the board's red LED, so a
wire taps it for GP26 (§5.2). GP32–36 also go to the board's SP/CE
socket, which this build doesn't use.

Power pads used: **3V3** (always on; feeds the wheel and the interface
board) and **GND**. VBUS and VSYS aren't needed. Leave **3V3_EN**
unconnected.

## 5. Circuit design

### 5.1 The controller board

* Flash new firmware over USB-C, with the case closed: Settings →
  Update Firmware, MENU + SELECT held at wake-up, or picotool
  (FIRMWARE.md, "Updating the firmware"). For the very first flash, or to
  recover from firmware that crashes at startup, hold **BOOT** and switch
  the board off and on with its **POWER** button (or tap RESET), then
  copy `ripod.uf2` to the drive that appears.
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
| Charger | MCP73831. **Modified:** R18 (on PROG) changed from 4.7 kΩ (≈215 mA) to **2.0 kΩ (≈500 mA)**, the chip's maximum | Charges whenever USB is plugged in, awake or asleep. A 1000 mAh cell takes about 2½ h from empty instead of 5 (a 2000 mAh cell about 5 h instead of 10). The chip slows the charge when it gets hot, so expect a little less in a closed case. Use a USB-C charger: a computer's USB 2.0 port is only specified for 500 mA in total. |
| Protection | XB6096I2S | Over-discharge, over-charge and over-current. Up to 800 mA load (more with the "+1A Mode" trace, which this build doesn't need). |
| Master switch | POWER button → 74LVC1G74 toggle latch → battery FETs | On by default when the battery is connected. It is only reachable with the case open, so use it as a storage/shipping switch and leave it on. |
| 3V3 | AP7366 LDO, 600 mA | Always on while the latch is on. |
| Battery sense | VBAT → 1.5 MΩ / 750 kΩ → GP43 (ADC3), switched off with 3V3 | `VBAT_DIVIDER 3` in `board.h`. Used only if the fuel gauge is missing. |
| VBUS sense | VBUS → 5.1 k / 5.1 k → radio WL_GPIO2 | Read through the CYW43 driver while awake. |

**Charger modification (R18).** R18 is the resistor on the MCP73831's
PROG pin (pin 5); charge current ≈ 1000 V / R. Find it next to the charger
with the schematic, check it reads 4.7 kΩ, and replace it with a 2.0 kΩ
1 % part of the same size (**⚠ verify** the footprint, probably 0402).

**Charge status (STAT).** The MCP73831's STAT pin (pin 1) drives the red
charge LED through 2 kΩ from VBUS. Solder a fine wire to the LED's pad
that connects to STAT (check with continuity to pin 1 of the charger),
then on the interface board: STAT → 12 kΩ → GP26, GP26 → 20 kΩ → GND.

| STAT | GP26 | Meaning |
|---|---|---|
| Low | ≈0 V | Charging (or no USB; the firmware checks VBUS too) |
| High (= VBUS) | ≈3.1 V | Charge complete |
| High-impedance | ≈2 V, undefined | Charger disabled or fault (no battery); rare |

Build with `CHG_STAT_WIRED=0` (in `board.h`) to skip the wire; the
firmware then guesses from the battery voltage.

**Fuel gauge (MAX17048).** A MAX17048 breakout (e.g. Adafruit 5580)
measures the cell and reports state of charge with Maxim's ModelGauge
algorithm, without a sense resistor or calibration. The firmware shows it
as the battery icon and as "Battery 87% 3.92 V" in About.

* Power the chip from the cell: the breakout's battery **+** and **−**
  pads go to the battery leads at the Pico board's battery pads. Its JST
  sockets can stay, except in layout B (§8.1).
* Its I2C pull-up supply (VIN) goes to **3V3** (always on), SDA → GP34,
  SCL → GP35. It has its own bus (I2C1, owned by core 0) because the DAC's
  I2C0 pull-ups lose power during sleep, and the MAX17048 stops tracking
  if SDA and SCL are both held low.
* If the breakout has a power LED, cut its jumper.
* **⚠ verify** the pad names on your breakout against its pinout.
* Optional: without it, the battery icon falls back to the GP43 voltage.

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

charger STAT (red LED pad) ── 12k ──┬── GP26
                                    └── 20k ── GND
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

* The wheel's flex is **8 pins at 0.5 mm pitch**. It plugs into an
  8-pin 0.5 mm FPC-to-DIP adapter with a ZIF socket. Find which of the 8
  pins are VCC, GND, CLK and DATA with §7.1.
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

The hold/jack flex is **12 pins at 0.5 mm pitch**. It plugs into a 12-pin
0.5 mm FPC-to-DIP adapter with a ZIF socket. Find which pins are which
with §7.2:

* Hold switch: one side to GND, the other to GP16 (internal pull-up). Set
  `HOLD_ACTIVE_LOW` to match.
* Jack: tip (L) → TLV320 HPL, ring (R) → HPR, sleeve → GND at the
  TLV320 breakout. A detect contact, if present, can go to spare GP27.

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

1. Photograph both sides of the flex and connector. The flex has 8 pins
   at 0.5 mm pitch; note which side its contacts are on, because ZIF
   sockets are either top- or bottom-contact.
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
* The flex has 12 pins at 0.5 mm pitch. Note which side its contacts
  are on (top- or bottom-contact ZIF socket).

## 8. Mechanical layout and assembly

### 8.1 Height and layout

The usable height inside the case is **14 mm**, from the inside of the
metal back shell to the parts in the front shell (TFT, click wheel).

**Layout A (default): 801860 beside the boards.** The battery
(8.0 × 18 × 60 mm, about 1000 mAh) lies on the back shell alongside the
Pico board instead of under it, so nothing is stacked:

| Column | Height |
|---|---|
| Battery: Kapton 0.1 + foam tape 0.5 + 801860 8.0 mm | ≈8.6 mm (pouch cells swell with age; 5 mm spare) |
| Boards: Kapton 0.1 + foam tape 0.5 + Pico LiPo 2 XL W 9.9 mm | ≈10.5 mm (the tallest board) |

Every board fits as supplied, so no connectors need removing. Removing the
TLV320's unused 3.5 mm jack and speaker JST socket is still worthwhile:
it makes the board lighter and easier to fix flat.

**Width is the limit in this layout.** Across the case, the Pico board
(21 mm) and the battery (18 mm) take about 39 mm. The A1059 is about 61 mm
wide outside, so roughly 15–18 mm is left for the other boards.
**⚠ verify** the inside width of your case, and the battery's length:
the protection board usually adds 3–5 mm to the 60 mm. Lay the parts out
on a cardboard template of the back shell before fixing anything.

**Layout B (alternative): 405080 under the boards.** A 4.0 × 50 × 80 mm
cell (about 2000 mAh) under the boards doubles the battery life, but the
boards then have only about 9.2 mm:

| Layer | Height |
|---|---|
| Kapton lining on the back shell | 0.1 mm |
| Foam tape under the battery | 0.5 mm |
| 405080 LiPo | 4.0 mm (pouch cells can be up to 4.2 mm, and swell with age) |
| Insulating sheet over the battery | 0.2 mm |
| **Battery layer** | **≈4.8 mm** |
| **Left for the boards, including their tape** | **≈9.2 mm** |

In layout B the boards don't fit as supplied. The Pico LiPo 2 XL W is
9.9 mm tall including its connectors, and the TLV320 breakout is 7.1 mm
tall including its 3.5 mm jack. Remove the connectors this build doesn't
need:

* **Pico LiPo 2 XL W:** remove the **JST-PH battery socket** (hot air,
  or plenty of flux and a wide tip) and solder the battery leads straight
  to its two pads. **Mark the polarity before removing the socket.** Fit
  the battery leads with strain relief (a dab of hot glue or Kapton). The
  tallest remaining part is the USB-C socket. **⚠ verify** the height
  after removal with calipers; it must be no more than about 8.5 mm to
  leave room for the foam tape.
* **TLV320 breakout:** remove the **3.5 mm jack** and the **speaker JST
  socket**. Neither is used, because the headphones connect through the
  HPL/HPR pads.
* **Fuel gauge:** remove its JST sockets.
* **microSD breakout, FPC adapters, interface board:** low already (about
  3–4 mm with the socket). Keep wires flat and don't fit header pins
  anywhere.

If the Pico board still doesn't fit, use a **305080** LiPo (3.0 mm,
roughly 1200–1500 mAh) instead. That gains 1 mm at the cost of about a
third of the battery life.

In both layouts, keep the interface board low: lay TO-92 parts over on
bent legs and solder SOT-23 adapter boards flat to the perfboard, without
pin headers.

### 8.2 Placement

**Layout A**, from the back of the case to the front:

1. **Metal back shell**, lined with Kapton tape. The Pico board now sits
   directly on it, so cover the whole area under the boards.
2. Across the case, side by side, each fixed with thin double-sided foam
   tape (not a hard adhesive, so the cell can be removed and has room to
   swell):
   * the **Pico LiPo 2 XL W** in the middle, along the length of the case,
     with its **USB-C at the bottom edge**, lined up with the old 30-pin
     dock opening. Its battery socket then faces the top.
   * the **801860 LiPo** along one side of it, at the bottom end. Route
     its lead up along the board to the battery socket or pads.
   * the **TLV320 breakout** (33.7 × 25.4 mm) at the top, close to the
     headphone jack, in the space beyond the end of the battery.
   * the **microSD breakout**, the **fuel gauge** and the **interface
     board** along the other side of the Pico board;
   * the three **FPC adapter boards** next to where each flex arrives:
     the wheel's and the display's from the front shell, the hold/jack
     flex at the top.
3. **Front shell**: TFT behind the window in its frame, click wheel.

**Layout B** stacks instead: back shell with Kapton, the **405080**
(long side along the case, lead toward the top) on foam tape, an
**insulating sheet** (0.1–0.2 mm Kapton or fish paper) over it, then the
boards laid flat on top in the same positions as layout A, then the front
shell.

### 8.3 Notes

* USB-C: a small 3D-printed insert in the dock opening holds the board's
  USB-C socket flush with the case.
* Check the **battery polarity** against the + and − marks next to the
  board's battery socket or pads before connecting. Many LiPo cells are
  sold with their red and black leads in the opposite JST position to
  Pimoroni's, so go by the board markings, not the plug. If the plug is
  reversed, swap its two crimp pins (lift each latch with a needle) or cut
  it off and solder the leads to the pads.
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
| Sleep (RP2350 P1.7, LDO, flash and PSRAM standby, fuel gauge ≈3–25 µA, wheel idle; power LED cut) | ≈0.1–0.3 mA + wheel idle current |

| Use | 801860, ≈1000 mAh (layout A) | 405080, ≈2000 mAh (layout B) |
|---|---|---|
| Playing, screen off | ≈15 h | ≈30 h |
| Playing, backlight 60 % | ≈8 h | ≈16 h |
| Bluetooth streaming, screen off | ≈10 h | ≈20 h |
| Sleep | ≈2–4 months | months |

These assume about 90 % of the rated capacity is usable. Standby depends
mostly on the click wheel's idle current, which is still to be measured.

## 11. Open risks

| Risk | Mitigation |
|---|---|
| Wheel protocol details (edge, voltage, whether the host must poll, CLK idle level) differ from the Rockbox-derived description | Capture first (§7.1). The PIO program, decoder and wake edge are small and easy to adapt. |
| The wheel (8-pin) or hold/jack (12-pin) flex is too thick or too thin for the adapter's ZIF socket (most take 0.3 mm), or its contacts are on the wrong side | Buy adapters with the matching top- or bottom-contact socket. Or transplant the matching connector from the old logic board onto a 0.5 mm adapter. |
| TLV320 register setup (written from the datasheet and Adafruit's drivers) needs adjusting | All of it is in `codec_tlv320.c`. Read registers back over I2C while debugging. |
| TFT doesn't sit flush behind the window | Laser-cut or 3D-printed spacer. Choose a panel with a thin FPC exit. |
| Layout A: the battery and boards are too wide for the case | Measure first (§8.1). Move boards to the space beyond the end of the battery, or use layout B. |
| Layout B: the stack is too tall for the 14 mm inside the case | Remove the unused connectors (§8.1). If it is still too tall, use a 305080 battery. |
| exFAT and Microsoft licensing | FatFs's exFAT is fine for personal use. For distribution, consider FAT32-only (format the 64 GB card FAT32 with a tool, or `mkimage ... fat32`). |
