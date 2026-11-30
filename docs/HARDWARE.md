# iPod Click Wheel Micro hardware design

A replacement logic board for an iPod Click Wheel (4th generation, model
A1059, 2004). It reuses the enclosure, click wheel, battery, hold switch and
headphone jack. It replaces the PortalPlayer PP5020 board and the 40 GB hard
drive with an RP2350 microcontroller, a microSD card, an I2S DAC with a
headphone amp, and (by default) a 2.0" colour IPS TFT.

> **Status.** This is a design, not a validated board. Firmware for the
> portable parts (UI, library, decoding, FatFs) has been run in a desktop
> simulator. The RP2350 drivers have not run on hardware yet. Several
> facts about the A1059 internals have to be measured on your unit; they are
> marked **⚠ verify** below.

---

## 1. Key decisions

| Area | Choice | Why |
|---|---|---|
| MCU | **RP2350A** (QFN-60, 2× Cortex-M33 @150 MHz with FPU, 520 KB SRAM) | PIO state machines decode the click-wheel bus and generate I2S with no CPU load. Two cores: one runs the UI, the other runs audio. Enough RAM for a framebuffer plus an Ogg Vorbis decoder without PSRAM. Cheap, low power, and well documented. |
| Storage | microSD (SDXC 64 GB) in SPI mode, FAT32 or **exFAT** | A 64 GB card comes formatted as exFAT. FatFs reads both. SPI at 25 MHz gives about 2.5 MB/s, roughly 60× the data rate of a 320 kbps Vorbis stream. |
| Display | **Default: 2.0" 320×240 ST7789V IPS TFT.** Optional: reuse the original 160×128 4-gray LCD | The original panel's flex pinout and controller setup are not publicly documented (see §7.2). The 2.0" 4:3 TFT is 40.6 × 30.5 mm active. The 4G's 2.0" 5:4 window is about 39.7 × 31.8 mm (computed from the diagonal), so it is a near drop-in. Both drivers are in the firmware. |
| Audio | **PCM5102A** I2S DAC → **TPA6132A2** headphone amp | The DAC uses its internal PLL, so no MCLK and no I2C setup are needed. The DirectPath amp needs no output capacitors. Volume is digital, 32 steps of 1.5 dB. |
| Codec | Ogg Vorbis (Tremor, integer), plus WAV | Tremor "lowmem" decodes in about 100–200 KB of heap on the M33. |
| Power | BQ24073 charger/power path, TPS63802 buck-boost to 3.3 V, soft-power latch | Charges from USB. A true-off state draws µA, and touching the wheel wakes the player as on the original. |
| USB | USB-C receptacle in the dock opening | Used for charging, plus "disk mode": the SD card appears to a computer as USB mass storage. USB is full-speed only (about 1 MB/s), so use a card reader for the first 64 GB load. |

## 2. Block diagram

```mermaid
flowchart LR
  USB[USB-C<br/>VBUS, D+/D-] --> CHG[BQ24073<br/>charger + power path]
  BAT[(Original Li-ion<br/>3.7 V)] <--> CHG
  CHG -- VSYS 3.4-5 V --> BB[TPS63802<br/>buck-boost 3.3 V]
  CHG -- VSYS --> AON[TPS7A02<br/>always-on 3.3 V]
  LATCH[74LVC1G74<br/>power latch] -- EN --> BB
  USB -- VBUS present --> BB
  AON --> WHEEL[Click wheel<br/>original]
  AON --> LATCH
  WHEEL -- CLK edge = wake --> LATCH
  BB --> MCU[RP2350A<br/>+ 4 MB QSPI flash]
  WHEEL -- CLK/DATA --> MCU
  MCU -- SPI0 --> LCD[2.0in ST7789 TFT<br/>or original LCD]
  MCU -- SPI1 --> SD[microSD 64 GB]
  MCU -- I2S PIO --> DAC[PCM5102A] --> AMP[TPA6132A2] --> JACK[3.5 mm jack<br/>original flex]
  MCU -- USB FS --> USB
  HOLD[Hold switch<br/>original] --> MCU
  MCU -- PWM --> PIEZO[Piezo clicker]
```

## 3. What is reused from the A1059

| Part | Reused? | Notes |
|---|---|---|
| Front and back shells, screws, mounting points | Yes | The new PCB follows the original logic-board outline. |
| Click wheel and its flex | **Yes** | Interfaced directly (§5.5). |
| Battery (1-cell Li-ion) | Yes, if healthy | Check capacity. The space freed by the HDD (about 54 × 78 mm) also fits a larger LiPo pouch, for example 1200–1500 mAh at 5 mm thick. |
| Hold switch + headphone jack flex | Yes | These are passive contacts, so the pinout can be found with a multimeter (§7.3). |
| LCD | Optional | See §7.2. The default build uses a new TFT behind the original window. |
| Piezo clicker | Optional | It sits on the old logic board. Transplant it or use a new 12 mm piezo. |
| 40 GB HDD, PP5020 board, dock connector | No | Replaced by microSD, the new board and USB-C. |

## 4. Pin map (RP2350A)

The firmware's `src/target/board.h` is authoritative. Every pin also exists
on a Raspberry Pi Pico 2, so the design can be built on a breadboard first
(§9).

| GPIO | Function | Notes |
|---|---|---|
| 0 / 1 | UART0 TX / RX | Debug console, 115200 8N1. Bring to test pads. |
| 2 | LCD SCK (SPI0) | 62.5 MHz |
| 3 | LCD MOSI (SPI0) | |
| 4 | LCD D/C | |
| 5 | LCD CS | |
| 6 | LCD RESET | |
| 7 | LCD backlight PWM | PWM3B, about 25 kHz, drives a MOSFET |
| 8 | WHEEL DATA | PIO1. DATA and CLK must be consecutive pins. |
| 9 | WHEEL CLK | Also feeds the wake latch (§5.3) |
| 10 | SD SCK (SPI1) | 400 kHz during init, then 25 MHz |
| 11 | SD MOSI (SPI1) | |
| 12 | SD MISO (SPI1) | 47 kΩ pull-up |
| 13 | SD CS | 47 kΩ pull-up |
| 14 | CHG_N | BQ24073 CHG (open drain), internal pull-up |
| 15 | HOLD | Hold switch to GND, internal pull-up (**⚠ verify** polarity) |
| 16 | spare | WR in the original-LCD build |
| 17 | PIEZO | PWM0B → NPN → piezo, 4 kHz tick |
| 18 | I2S DIN | PIO0 |
| 19 | I2S BCLK | PIO0 side-set. BCLK and LRCK must be consecutive pins. |
| 20 | I2S LRCK | |
| 21 | spare | D5 in the original-LCD build |
| 22 | AMP_EN | TPA6132A2 EN, plus PCM5102A XSMT through RC |
| 23 / 25 / 29 | spare | Used by the original-LCD build (custom board only) |
| 24 | VBUS_DET | VBUS through 10 k / 20 k divider |
| 26 | VBAT ADC (ADC0) | VSYS/BAT through 1 M / 1 M divider, 100 nF to GND |
| 27 | PWR_CLR_N | Clears the power latch, which turns the player off |
| 28 | PWR_SET_N | Sets the power latch, which keeps the player on |

**Bluetooth variant** (`-DBLUETOOTH=ON`, see FIRMWARE.md): a Pico 2 W, or a
custom board with a CYW43439 radio (for example the Raspberry Pi RM2
module), wired as on the Pico 2 W. GP23, GP24, GP25 and GP29 then belong to
the radio, so **VBUS_DET moves from GP24 to GP16**, and the original LCD
can't be used. On a Pico 2 W breadboard, wire VBUS (pin 40) to GP16 through
the 10 k / 20 k divider.

## 5. Circuit design

### 5.1 MCU core

* Use the RP2350A minimal design from Raspberry Pi's "Hardware design with
  RP2350": 12 MHz crystal, W25Q32JV (4 MB) QSPI flash, the on-chip core
  SMPS with a 3.3 µH inductor, and 100 nF decoupling on every IOVDD pin.
* Expose BOOTSEL (a button or pad) and SWD (SWCLK/SWDIO/GND pads) for
  flashing. UF2 drag-and-drop over the USB-C port also works.
* A 4-layer, 0.8 mm PCB with a solid ground plane is strongly recommended
  for audio quality.

### 5.2 Battery, charging, regulation

| Block | Part | Configuration |
|---|---|---|
| Charger + power path | **BQ24073** | ISET for 500 mA charge (≈0.6 C on an 800 mAh cell). ILIM for 1.5 A input. EN1/EN2 set for 500 mA USB mode. Connect TS to the battery thermistor if the pack has one (**⚠ verify** 2 or 3 wires); otherwise use a 10 kΩ resistor to GND. CHG goes to GP14. OUT = VSYS. |
| Main 3.3 V | **TPS63802** buck-boost | VSYS → 3.3 V at up to 2 A. Buck-boost keeps 3.3 V down to an empty cell (about 3.0 V), which an LDO would not. EN comes from the latch or VBUS (§5.3). 11 µA Iq. |
| Always-on 3.3 V | **TPS7A0233** LDO | VSYS → 3.3 V with 25 nA Iq. Powers only the click wheel, the latch and its pull-ups. |
| Battery sense | 1 M / 1 M divider + 100 nF | On VSYS (≈ battery voltage when unplugged). Draws 2 µA. |
| USB-C | 16-pin receptacle | 5.1 kΩ from CC1 and CC2 to GND (sink). D+/D- go to the RP2350 USB pins with 27 Ω series resistors. Add a TVS (e.g. USBLC6-2) for ESD. |

### 5.3 Soft power: off, and wake from the wheel

The original iPod is "off" but wakes when a wheel button is pressed. This
design copies that with a D flip-flop powered from the always-on rail:

```
            always-on 3V3
                 │
   WHEEL_CLK ──►─┤CLK   74LVC1G74   Q├──►|──┬── TPS63802 EN
         3V3 ────┤D                    │      │   (1 MΩ to GND)
 PWR_SET_N ──────┤PRE (pull-up 100k)   │   VBUS_OK ──►|──┘
 PWR_CLR_N ──────┤CLR (pull-up 100k)   │
```

* With the player off, any wheel activity toggles CLK. Q goes high, the
  3.3 V regulator starts and the RP2350 boots.
* The first thing the firmware does is pulse **PWR_SET_N** (`board_init()`),
  which makes the latch stick even if the regulator was enabled by VBUS.
* To power off ("hold ▶❙❙ for 2 s"), the firmware saves its resume point and
  pulls **PWR_CLR_N** low. Q goes low and the regulator stops. If USB is
  connected, VBUS keeps the regulator on: the firmware re-arms the latch and
  turns the screen off instead.
* If HOLD is on at boot, the firmware powers straight back off, as on the
  original.
* **⚠ verify:** RP2350 GPIOs must not back-power from the wheel lines while
  the MCU is unpowered. The RP2350 datasheet specifies fail-safe GPIOs;
  confirm this for your silicon revision. If in doubt, add 1 kΩ series
  resistors on WHEEL_CLK/DATA.
* **⚠ verify:** measure the wheel's idle current. Off-state drain is
  roughly wheel idle current + 1 µA. If the wheel draws too much
  (>~200 µA), gate its supply and use the HOLD switch as the wake source
  instead.

### 5.4 Audio

```
RP2350 ─ I2S ─► PCM5102A ─► 3.3k/1k pad ─► TPA6132A2 ─► 3.5 mm jack (original flex)
               SCK=GND (PLL)                 EN = GP22
               FMT=0 (I2S), FLT=0, DEMP=0    G0/G1: 0 dB
               XSMT ◄─ RC from GP22          VDD = 3.3 V
```

* The PCM5102A's internal PLL locks to BCLK. The firmware sends 32 × fs
  BCLK, 16-bit I2S, at any sample rate from 8 to 192 kHz.
* AVDD gets a ferrite and 10 µF. Keep the analog ground return away from
  the TFT backlight and SD current.
* The DAC's 2.1 Vrms full scale is far more than earbuds need, so pad it
  down about 4× before the amp. This also lowers the noise floor at normal
  listening levels.
* Pop control: firmware drives AMP_EN only while playing. XSMT follows
  AMP_EN through an RC (≈20 ms), so the DAC unmutes after the amp is up.
* Optional: wire the jack's switch contact to GP16 to pause when headphones
  are unplugged (not implemented in firmware yet).

### 5.5 Click wheel interface

The A1059 wheel is a capacitive ring with five dome switches and its own
controller. It is wired to the logic board through a flex. It talks to the
host over a 2-wire synchronous serial link (clock + data, wheel is the
master). Rockbox's `button-clickwheel.c` decodes the 32-bit packets as:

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

* Wheel VCC comes from the **always-on 3.3 V** rail (**⚠ verify** voltage
  on a powered original board: the 4G logic runs at 3.3 V). Add a 1 µF
  capacitor at the connector.
* CLK → GP9, DATA → GP8, each with a 47 kΩ pull-up to the always-on 3.3 V.
  CLK also goes to the latch.
* The firmware samples DATA on the rising CLK edge, LSB first. Both are
  build options (`WHEEL_SAMPLE_FALLING`, `WHEEL_INVERT`) in case your
  capture differs. Packets that fail validation trigger a resync on the
  next idle gap.
* **Connector:** desolder the wheel's FPC connector from the dead logic
  board (hot air, Kapton around it) and reuse it on the new PCB. Or measure
  pitch and pin count and buy a matching ZIF/LIF part. See §7.1 for the
  pinout procedure.

### 5.6 Display

**Default: 2.0" 240×320 ST7789V IPS** (bare panel with an FPC tail, the
kind used in the common "2 inch LCD module").

* SPI0 at 62.5 MHz, mode 3. Pixels are RGB565, sent by DMA straight from
  the framebuffer. A full frame takes about 20 ms.
* Panel orientation is set with `LCD_MADCTL`. Colour inversion is set with
  `LCD_INVERT`.
* Backlight: the LEDs are usually 4 in parallel at 15–20 mA each. Drive
  them from VSYS through a current-set resistor and a low-side N-MOSFET
  (e.g. DMG2302U) PWMed by GP7: R = (VSYS_min − Vf) / I_total.
* Mount the panel behind the original window with a 3D-printed or
  foam-tape frame. The active area is 40.6 × 30.5 mm (4:3). The original
  5:4 window is about 39.7 × 31.8 mm (2.0" diagonal), so trim or mask
  about 0.5 mm on each side. **⚠ verify** with calipers.

**Optional: reuse the original LCD.** See §7.2. Expect a reverse-
engineering project, not a drop-in.

### 5.7 microSD

* Use a push-push microSD socket on the PCB, with 47 kΩ pull-ups on CS,
  MISO, DAT1 and DAT2. Put 10 µF + 100 nF at the socket.
* The card sits inside the case. Load music through USB disk mode, or open
  the case and use a card reader for the first big transfer.

### 5.8 Clicker

12 mm piezo disc driven by an NPN (MMBT3904) from GP17, with a 1 kΩ base
resistor and a 1 kΩ resistor across the piezo. The firmware plays a 1.5 ms
4 kHz burst per scroll step (toggle it in Settings → Clicker).

## 6. Bill of materials (core parts)

| Ref | Part | Qty | Notes |
|---|---|---|---|
| U1 | RP2350A (QFN-60) | 1 | |
| U2 | W25Q32JVSSIQ, 4 MB QSPI flash | 1 | Firmware is about 300 KB; 4 MB leaves room |
| Y1 | 12 MHz crystal, 3225 | 1 | ABM8-272-T3 or similar |
| L1 | 3.3 µH, RP2350 core SMPS | 1 | Per RP2350 hardware guide |
| U3 | BQ24073RGTR | 1 | Charger and power path |
| U4 | TPS63802DLAR | 1 | 3.3 V buck-boost + 0.47 µH inductor |
| U5 | TPS7A0233DBVR | 1 | Always-on LDO |
| U6 | SN74LVC1G74DCUR | 1 | Power latch |
| U7 | PCM5102APWR | 1 | DAC |
| U8 | TPA6132A2RTER | 1 | Headphone amp |
| U9 | USBLC6-2SC6 | 1 | USB ESD |
| J1 | USB-C 16-pin receptacle, mid-mount | 1 | In a 3D-printed dock-opening insert |
| J2 | microSD push-push socket | 1 | |
| J3 | Wheel FPC connector | 1 | Transplanted or matched (§5.5) |
| J4 | TFT FPC connector | 1 | Match the panel you buy |
| J5 | Hold/jack flex connector | 1 | Transplanted or matched (§7.3) |
| LCD | 2.0" 240×320 ST7789V IPS panel | 1 | |
| Q1, Q2 | DMG2302U (backlight), MMBT3904 (piezo) | 2 | |
| — | Piezo 12 mm, passives, test pads | — | |
| — | 64 GB microSDXC (A1/U1 class or better) | 1 | |

## 7. Reverse-engineering the A1059 parts

**Capture first, desolder later.** Most dead 4G iPods have a failed hard
drive, not a failed logic board. If yours still shows the Apple logo, the
folder icon or the "sad iPod", its LCD and wheel are working. That is the
only easy chance to record exactly how the original board drives them.

You need a multimeter, a cheap 8-channel 24 MHz logic analyser (sigrok/PulseView),
fine wire (0.1 mm enamelled) and a microscope or loupe.

### 7.1 Click wheel flex

1. Photograph both sides of the flex and connector. Count pins and measure
   the pitch.
2. With the iPod unpowered, use continuity mode to find GND: the pins
   that connect to the wheel PCB's large copper areas or shield.
3. Power the iPod (battery or dock). Measure each pin against GND. The
   steady 3.0–3.3 V pin is VCC.
4. Tack wires onto the remaining pins and record them with the logic
   analyser at ≥4 MHz while you touch, spin and press the wheel. The pin
   with regular bursts is CLK and the pin that varies is DATA. In
   PulseView, add a "SPI" decoder (CLK + MOSI = DATA, LSB first, 32-bit
   words). Check that the words match the table in §5.5. Note which edge
   DATA is stable on, and whether the host ever drives a line.
5. Record the CLK frequency and the gap between packets. The firmware
   resyncs on a 300 µs gap; adjust `wait_idle_gap()` if needed.
6. On the new hardware, build with `-DWHEEL_DEBUG=1` to print raw words
   on the UART.

If the original board is dead, power only the wheel from a bench supply
at 3.3 V through a 100 Ω resistor (current-limited to 20 mA) once you know
GND and VCC from step 2 and from the controller IC's datasheet pinout. Then
capture as in step 4.

### 7.2 Original LCD (optional)

The 4G LCD module is 160×128 at 2 bits per pixel. Its controller is
programmed like a Hitachi HD66753 (Rockbox drives it through registers
R00–R12 with 16-bit values sent as two bytes, high first). The firmware
includes `lcd_hd66753.c`, which drives an 8080-style 8-bit bus (D0–D7, RS,
WR) by bit-banging. The bus pins can sit on any GPIOs (a lookup table maps
each byte to GPIO bits).

What is unknown, and how to find it:

* **Flex pinout:** capture all lines while the original board boots. The
  8 data lines toggle together. RS and WR are the strobes. Find the
  supply pins by measuring.
* **Init values** (power control, driver output, contrast): decode the
  register writes during boot from the capture. Replace the
  "starting-point" table in `lcd_init()`.
* **GRAM addressing and bit order:** adjust `HD_ROW_STRIDE_SHIFT` and the
  pixel packing order in `lcd_update()` until a test pattern renders
  correctly.
* **Backlight:** white LEDs on the flex. Measure Vf and drive them like
  the TFT backlight.

Build with `-DLCD=HD66753`. The UI switches to a 160×128, 4-gray layout
(`docs/img/ui_mono.png`).

### 7.3 Hold switch and headphone jack flex

This flex is passive (jack contacts, the hold switch, and possibly the
remote-connector contacts). Use the multimeter only:

* Hold switch: find the pin pair whose continuity changes when you slide
  HOLD. Wire one side to GND and the other to GP15 (pulled up). Set
  `HOLD_ACTIVE_LOW` to match.
* Jack: find tip (L), ring (R) and sleeve (GND) by continuity with a plug
  inserted. Wire them to the TPA6132A2 outputs and GND. A detect switch,
  if present, can go to GP16.

## 8. Mechanical notes

* The new board replaces the logic board and uses the same standoffs. Get
  the outline by scanning the old board on a flatbed scanner at 600 dpi
  next to a ruler, then trace it in KiCad.
* Put the microSD socket, DAC and amp where the HDD used to be. That area
  is free and away from the LCD backlight.
* Line the steel back shell with Kapton where it faces the PCB.
* USB-C: fit a mid-mount receptacle in a small 3D-printed insert in the
  30-pin dock opening.

## 9. Breadboard bring-up (before making the PCB)

| Module | Connects to |
|---|---|
| Raspberry Pi Pico 2 | Uses the same pin map as §4. Skip the power latch; USB powers the Pico. |
| 2.0" ST7789 240×320 module | GP2–GP7 |
| PCM5102A breakout (with SCK tied to GND) | GP18–GP20; headphones into its jack |
| microSD breakout (SPI) | GP10–GP13 |
| Click wheel on an FPC breakout board | GP8/GP9 + 3.3 V + GND |
| Hold: any SPDT switch | GP15 to GND |

Bring-up order:

1. **UART banner.** Flash `ipodmicro.uf2` and confirm "iPod Click Wheel Micro boot" on
   GP0.
2. **Display.** You should see the white boot screen, then the "No card" or
   menu screen. If the image is mirrored or rotated, adjust `LCD_MADCTL`.
3. **SD.** Insert a card formatted exFAT or FAT32 with music. "Updating
   Library" runs, then the menu appears.
4. **Wheel.** Use `-DWHEEL_DEBUG=1` and check the packet words on the
   UART. Fix the edge or scroll direction with `WHEEL_SAMPLE_FALLING` or
   `WHEEL_INVERT`.
5. **Audio.** Play a song. If left and right are swapped, the I2S framing
   is wrong; check the BCLK/LRCK pin order.
6. **USB disk mode.** Plug into a computer. "Disk Mode" should appear and
   the card should mount.

## 10. Power budget (estimates, to be measured)

| State | Estimate |
|---|---|
| Playing, screen off (RP2350 both cores ≈30 mA, SD ≈10 mA avg, DAC+amp ≈15 mA) | ≈55–65 mA |
| Playing, backlight 60 % | ≈100–120 mA |
| Off (latch, LDO, wheel idle) | ≈ wheel idle current + 1 µA |

With an 800 mAh cell that is roughly **12–14 h** of playback with the
screen off. A 1500 mAh pouch in the HDD space would give roughly 25 h.

## 11. Open risks

| Risk | Mitigation |
|---|---|
| Wheel protocol details (edge, voltage, whether the host must poll) differ from the Rockbox-derived description | Capture first (§7.1). The PIO program and decoder are small and easy to adapt. |
| Wheel FPC connector cannot be sourced | Transplant it from the dead board. |
| TFT does not sit flush behind the window | Laser-cut or 3D-printed spacer. Choose a panel with a thin FPC exit. |
| exFAT and Microsoft licensing | FatFs's exFAT is fine for personal use. For distribution, consider FAT32-only (format the 64 GB card FAT32 with a tool, or `mkimage ... fat32`). |
