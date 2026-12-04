# ribanPod bill of materials

Everything needed to build one ribanPod into an iPod Click Wheel (4th
generation, A1059) case. References (Q1, R_BL…) match the circuit in
[HARDWARE.md](HARDWARE.md) §5.3. Part numbers are examples. Equivalents
are fine where the notes allow it.

## Modules

| # | Part | Qty | Example | Notes |
|---|---|---|---|---|
| 1 | **Pimoroni Pico LiPo 2 XL W** | 1 | Pimoroni PIM776 | RP2350B, RM2 Bluetooth, 16 MB flash, 8 MB PSRAM, USB-C, MCP73831 charger, battery protection. 77 × 21 mm. Fit no headers. Cut the power-LED trace (§5.1). |
| 2 | **LiPo battery, 405080** | 1 | 3.7 V, ≈2000 mAh, 4.0 × 50 × 80 mm | Must have a protection circuit and a **JST-PH 2.0 mm 2-pin** plug. Check the polarity against the board's markings (§8). |
| 3 | **TLV320DAC3100 I2S DAC + headphone amp breakout** | 1 | Adafruit 6309 | 33.7 × 25.4 mm. Uses HPL/HPR pads, I2C, I2S and RST. Its 3.5 mm jack and speaker output are unused. |
| 4 | **2.0" 240×320 ST7789V IPS TFT, bare panel** | 1 | Any 2.0" ST7789V panel with a plug-in SPI FPC tail | 4:3, 40.6 × 30.5 mm active area. Get the FPC pinout from the seller. |
| 5 | **microSD breakout, 3.3 V-only** | 1 | Adafruit 4682 | No regulator or level shifter. Add pull-ups if it has none (row 19). |
| 6 | **microSDXC card, 64 GB** | 1 | Any A1 / U1 or better | Formatted exFAT (as shipped) or FAT32. |

## FPC adapter boards

FPC/FFC-to-DIP adapters with a ZIF socket on one side and 2.54 mm pads on
the other. Universal 0.5 mm / 1.0 mm pitch boards come in most pin counts;
some ship with the ZIF socket loose, to solder on.

| # | Part | Qty | Notes |
|---|---|---|---|
| 7 | FPC adapter for the **TFT panel** | 1 | Match the panel tail's pitch and pin count (often 0.5 mm). |
| 8 | FPC adapter for the **click-wheel flex** | 1 | **⚠ measure** the pitch and pin count (HARDWARE.md §7.1). |
| 9 | FPC adapter for the **hold / headphone-jack flex** | 1 | **⚠ measure** the pitch and pin count (HARDWARE.md §7.2). |

## Interface board

Discrete parts for the peripheral switch, backlight, clicker and
pull-ups. Mount them on a small piece of perfboard (row 22) or on SOT-23
adapters.

| # | Ref | Part | Qty | Example | Notes |
|---|---|---|---|---|---|
| 10 | Q1 | P-MOSFET, logic level, SOT-23 | 1 | Diodes DMG2305UX-7 | Peripheral power switch on 3V3. Vgs(th) under 1.5 V. |
| 11 | Q2 | N-MOSFET, logic level, SOT-23 | 1 | Diodes DMG2302U-7 | Backlight low-side switch. |
| 12 | Q3 | NPN transistor, SOT-23 | 1 | MMBT3904 | Piezo driver. Skip it if you don't want the clicker. |
| 13 | — | Piezo disc, 12 mm | 1 | Any 12 mm piezo transducer | Or transplant the original from the old logic board. Optional. |
| 14 | — | Resistor 47 kΩ | 2 | 0805 or 1/8 W | Wheel CLK and DATA pull-ups. |
| 15 | — | Resistor 100 kΩ | 2 | | Q1 gate pull-up and Q2 gate pull-down. |
| 16 | — | Resistor 100 Ω | 2 | | Q1 and Q2 gate resistors. |
| 17 | — | Resistor 1 kΩ | 2 | | Q3 base, and across the piezo. |
| 18 | R_BL | Resistor, 10 Ω, 1/4 W | 1 (+ spares) | | Backlight current. Start at 10 Ω, measure, and reduce toward the panel's rated current (§5.3). Have 4.7 Ω and 2.2 Ω on hand. |
| 19 | — | Resistor 47 kΩ | 4 | | microSD pull-ups on CS, DO, DAT1, DAT2. Only if the breakout has none. |
| 20 | — | Capacitor 10 µF, ceramic, 6.3 V+ | 2 | 0805 | Switched 3V3 rail and the microSD breakout. |
| 21 | — | Capacitor 1 µF and 100 nF, ceramic | 1 each | 0805 | 1 µF at the wheel's VCC, 100 nF at the microSD breakout. |
| 22 | — | Perfboard, thin, ≈25 × 20 mm, or SOT-23-to-DIP adapters ×3 | 1 | | Keep it thin; it sits on top of the battery. |

## Wiring and mechanical

| # | Part | Qty | Notes |
|---|---|---|---|
| 23 | Silicone hook-up wire, 30 AWG, several colours | ≈2 m | Board-to-board wiring. |
| 24 | Enamelled copper wire, 0.1 mm | ≈1 m | Logic-analyser taps (HARDWARE.md §7) and tight spots. |
| 25 | JST-PH 2-pin crimp housing and contacts | 1 set | Only if the battery's polarity has to be swapped. |
| 26 | Kapton (polyimide) tape, 10–20 mm | 1 roll | Lines the back shell and insulates the boards. |
| 27 | Kapton or fish-paper sheet, 0.1–0.2 mm | ≈60 × 90 mm | Between the battery and the boards. |
| 28 | Double-sided foam tape, thin (0.5–1 mm) | small roll | Holds the battery and boards. Not hard adhesive on the battery. |
| 29 | Heat-shrink tubing, 1.5 and 3 mm | some | |
| 30 | 3D-printed **TFT frame** | 1 | Holds the panel behind the original window and masks the extra 0.5 mm per side. |
| 31 | 3D-printed **USB-C insert** for the dock opening | 1 | Holds the board's USB-C socket flush with the case. |

## Reused from the A1059

| Part | Notes |
|---|---|
| Front and back shells, screws | |
| Click wheel and its flex | Into adapter 8. |
| Hold switch + headphone-jack flex | Into adapter 9. |
| Piezo (optional) | Instead of row 13. |

Not reused: the original logic board, hard drive, LCD and battery.

## Tools

Fine-tip soldering iron, flux, solder wick, multimeter, a USB-C cable,
calipers, a cheap 8-channel 24 MHz logic analyser (sigrok/PulseView) for
the click-wheel capture, iPod opening tools, and optionally a hot-air
station for transplanting flex connectors.
