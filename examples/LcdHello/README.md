# LcdHello — setting up the 16x2 LCD

Prints "Hello, Otto!" and a seconds counter on a 16x2 character LCD over I2C.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings. This file is just the
component.

## What you need

- XIAO ESP32S3 (Sense board can stay on; it isn't used)
- a **1602 / 16x2 character LCD with I2C built in** — just 4 pins (GND,
  VCC, SDA, SCL) coming out of the module's side. If your LCD has a row of
  16 bare pins instead, it's the wrong module for this sketch
- four jumper wires

## Wiring

| LCD pin | Goes to |
|---|---|
| SDA | pad **D4** |
| SCL | pad **D5** |
| VCC | pad **5V** (VUSB) |
| GND | pad **GND** |

**Why 5V and not 3.3V:** below 5V this module can't develop the contrast
voltage the glass needs — everything *communicates* fine, the backlight
lights, and the screen stays perfectly blank. There's no contrast
potentiometer to turn up to compensate. The 3V3 pin and a 3.7V LiPo are
both too low: only the 5V pad (VUSB) runs it.

## Library

`LiquidCrystal_PCF8574` by Matthias Hertel (2.x), from Library Manager.

## Run it

1. **File → Examples → OttoFinder → LcdHello**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. Backlight on, "Hello, Otto!" on top, "alive for Ns" counting up below.

## If the screen is blank

Work down this list in order — each row rules something out:

| Symptom | Meaning |
|---|---|
| backlight OFF | the module has no power, or no common ground — check VCC/GND |
| backlight ON, serial says "nothing at 0x27" | bus problem: SDA/SCL swapped, or your module answers at 0x3F — change `LCD_ADDR` in the sketch |
| backlight ON, serial happy, screen blank | **VCC is too low.** This module has no contrast pot to turn — it needs 5V on VCC; 3.3V and a 3.7V LiPo both leave it blank. See above |
| rows of solid rectangles | contrast is fine but the display never got initialised — press reset; if it persists, power the LCD before/with the board, not after |

## Quirks worth knowing

- **Address roulette:** these modules ship at 0x27 or 0x3F depending on the
  chip variant. If 0x27 answers nothing, the sketch says so — change
  `LCD_ADDR` to 0x3F and re-upload.
- **Servos garble the LCD on USB power.** A servo starting up gulps current,
  the 5V rail sags, and the HD44780 scrambles or blanks until re-initialised.
  Not a wiring fault — give servos their own supply in a full robot.
- **The 5V pad is dead on battery** (it's VUSB, fed from the USB lead), so
  this wiring only works while plugged in — the board's 3.7V LiPo can't run
  the LCD.
- **Pads vs GPIOs:** D4/D5 on the silkscreen are GPIO 5/6 in code — that's
  why the sketch says `LCD_SDA 5`.
