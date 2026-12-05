# riPod bill of materials

Everything needed to build one riPod into an iPod Click Wheel (4th
generation, A1059) case. References (Q1, R_BL…) match the circuit in
[HARDWARE.md](HARDWARE.md) §5.3. Part numbers are examples. Equivalents
are fine where the notes allow it.

## Modules

| # | Part | Qty | Example | Notes |
|---|---|---|---|---|
| 1 | **Pimoroni Pico LiPo 2 XL W** | 1 | Pimoroni PIM776 | RP2350B, RM2 Bluetooth, 16 MB flash, 8 MB PSRAM, USB-C, MCP73831 charger, battery protection. 77 × 21 mm. Fit no headers. Cut the power-LED trace (HARDWARE.md §5.1). Keep the JST socket (remove it only for the stacked layout B, HARDWARE.md §8.1). |
| 2 | **LiPo battery, 801860** | 1 | 3.7 V, ≈1000 mAh, 8.0 × 18 × 60 mm | Must have a protection circuit. Sits beside the Pico board (HARDWARE.md §8.1, layout A). Plugs into the board's JST-PH socket, or solder its leads to the pads. Check the polarity against the board's markings (HARDWARE.md §8.3). For twice the battery life: 405080 (≈2000 mAh, 4.0 × 50 × 80 mm) under the boards, layout B. |
| 3 | **PCM5102A I2S DAC board** | 1 | Common purple PCM5102A module (GY-PCM5102) | I2S in, line out. Set FLT, DEMP and FMT low, tie SCK to GND, and leave XSMT for GP21 (HARDWARE.md §5.4). Powered from 3V3_SW. Fit no headers. Remove its unused 3.5 mm jack (needed for height only in layout B). |
| 4 | **2.0" 240×320 ST7789V IPS TFT, bare panel** | 1 | Any 2.0" ST7789V panel with a plug-in SPI FPC tail | 4:3, 40.6 × 30.5 mm active area. Get the FPC pinout from the seller. |
| 5 | **microSD breakout, 3.3 V-only** | 1 | Adafruit 4682 | No regulator or level shifter. Add pull-ups if it has none (row 21). |
| 6 | **microSDXC card, 64 GB** | 1 | Any A1 / U1 or better | Formatted exFAT (as shipped) or FAT32. |
| 7 | **TDA1308 headphone-amp board** | 1 | Any TDA1308 module that runs from 3.3 V | Fed from the DAC's line output through the divider in row 25. Its outputs must have coupling capacitors, 100–220 µF (HARDWARE.md §5.4). Powered from 3V3_SW. |

## FPC adapter boards

FPC/FFC-to-DIP adapters with a 0.5 mm-pitch ZIF socket on one side and
2.54 mm pads on the other. Some ship with the ZIF socket loose, to solder
on. ZIF sockets are top- or bottom-contact and most take 0.3 mm flex:
match the side the flex's contacts are on.

| # | Part | Qty | Notes |
|---|---|---|---|
| 8 | FPC adapter for the **TFT panel** | 1 | Match the panel tail's pitch and pin count (often 0.5 mm). |
| 9 | FPC adapter for the **click-wheel flex** | 1 | **8-pin, 0.5 mm pitch.** |
| 10 | FPC adapter for the **hold / headphone-jack flex** | 1 | **12-pin, 0.5 mm pitch.** |

## Board modification

| # | Ref | Part | Qty | Notes |
|---|---|---|---|---|
| 11 | R18 | Resistor 2.0 kΩ, 1 %, same size as the original (probably 0402) | 1 | Replaces the 4.7 kΩ on the Pico board's charger PROG pin: ≈500 mA charging instead of ≈215 mA (HARDWARE.md §5.2). |

## Interface board

Discrete parts for the peripheral switch, backlight, clicker and
pull-ups. Mount them on a small piece of perfboard (row 26) or on SOT-23
adapters.

| # | Ref | Part | Qty | Example | Notes |
|---|---|---|---|---|---|
| 12 | Q1 | P-MOSFET, logic level, SOT-23 | 1 | Diodes DMG2305UX-7 | Peripheral power switch on 3V3. Vgs(th) under 1.5 V. Alternative: Vishay Si2301 (marking A1SHB). |
| 13 | Q2 | N-MOSFET, logic level, SOT-23 | 1 | Diodes DMG2302U-7 | Backlight low-side switch. Alternative: Vishay Si2302 (marking A2SHB) or Si2300. |
| 14 | Q3 | NPN transistor, SOT-23 | 1 | MMBT3904 | Piezo driver. Skip it if you don't want the clicker. Alternative: BC548 (TO-92, pins C-B-E with the flat face toward you, not the same as the MMBT3904). |
| 15 | — | Piezo disc, 12 mm | 1 | Any 12 mm piezo transducer | Or transplant the original from the old logic board. Optional. |
| 16 | — | Resistor 47 kΩ | 2 | 0805 or 1/8 W | Wheel CLK and DATA pull-ups. |
| 17 | — | Resistor 100 kΩ | 2 | | Q1 gate pull-up and Q2 gate pull-down. |
| 18 | — | Resistor 100 Ω | 2 | | Q1 and Q2 gate resistors. |
| 19 | — | Resistor 1 kΩ | 2 | | Q3 base, and across the piezo. |
| 20 | R_BL | Resistor, 10 Ω, 1/4 W | 1 (+ spares) | | Backlight current. Start at 10 Ω, measure, and reduce toward the panel's rated current (§5.3). Have 4.7 Ω and 2.2 Ω on hand. |
| 21 | — | Resistor 47 kΩ | 4 | | microSD pull-ups on CS, DO, DAT1, DAT2. Only if the breakout has none. |
| 22 | — | Capacitor 10 µF, ceramic, 6.3 V+ | 2 | 0805 | Switched 3V3 rail and the microSD breakout. |
| 23 | — | Capacitor 1 µF and 100 nF, ceramic | 1 each | 0805 | 1 µF at the wheel's VCC, 100 nF at the microSD breakout. |
| 24 | — | Resistors 12 kΩ and 20 kΩ | 1 each | | Divider from the charger's STAT pin to GP26 (HARDWARE.md §5.2). |
| 25 | — | Resistors 4.7 kΩ and 2.2 kΩ | 2 each | | Level divider between the DAC's line output and the amp's input, one pair per channel (HARDWARE.md §5.4). Adjust the 2.2 kΩ by ear. |
| 26 | — | Perfboard, thin, ≈25 × 20 mm, or SOT-23-to-DIP adapters ×3 | 1 | | Keep it thin; it sits on top of the battery in layout B. |

## Wiring and mechanical

| # | Part | Qty | Notes |
|---|---|---|---|
| 27 | Silicone hook-up wire, 30 AWG, several colours | ≈2 m | Board-to-board wiring. |
| 28 | Enamelled copper wire, 0.1 mm | ≈1 m | Logic-analyser taps (HARDWARE.md §7) and tight spots. |
| 29 | Hot glue or Kapton | — | Strain relief for the battery leads soldered to the board. |
| 30 | Kapton (polyimide) tape, 10–20 mm | 1 roll | Lines the back shell and insulates the boards. |
| 31 | Kapton or fish-paper sheet, 0.1–0.2 mm | ≈60 × 90 mm | Between the battery and the boards (layout B only). |
| 32 | Double-sided foam tape, thin (0.5–1 mm) | small roll | Holds the battery and boards. Not hard adhesive on the battery. |
| 33 | Heat-shrink tubing, 1.5 and 3 mm | some | |
| 34 | 3D-printed **TFT frame** | 1 | Holds the panel behind the original window and masks the extra 0.5 mm per side. |
| 35 | 3D-printed **USB-C insert** for the dock opening | 1 | Holds the board's USB-C socket flush with the case. |

## Reused from the A1059

| Part | Notes |
|---|---|
| Front and back shells, screws | |
| Click wheel and its flex | Into the adapter in row 9. |
| Hold switch + headphone-jack flex | Into the adapter in row 10. |
| Piezo (optional) | Instead of row 15. |

Not reused: the original logic board, hard drive, LCD and battery.

## Tools

Fine-tip soldering iron, flux, solder wick, multimeter, a USB-C cable,
calipers, a cheap 8-channel 24 MHz logic analyser (sigrok/PulseView) for
the click-wheel capture, iPod opening tools, and a hot-air station (or a
wide tip and plenty of flux) to remove the connectors in HARDWARE.md §8.1 (layout B only).
