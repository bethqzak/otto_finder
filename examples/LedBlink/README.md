# LedBlink — the first sketch

The onboard LED and one external LED on pad D10 take turns blinking, once a
second. Proves the toolchain uploads and the board runs your code before any
real wiring starts.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings.

## What you need

- XIAO ESP32S3 (nothing else strictly required — the onboard LED works alone)
- one LED, any colour
- one resistor, 220R–1k
- two jumper wires

## Wiring

| From | To | |
|---|---|---|
| pad **D10** | resistor | then to the LED's long leg (anode) |
| LED short leg | pad **GND** | the flat side of the LED's rim marks it |

The resistor is not optional — a pad is rated for about 20mA, and an LED with
nothing limiting the current damages the pad quietly rather than blowing the
LED.

## Run it

1. **File → Examples → OttoFinder → LedBlink**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. The two LEDs alternate — one lit while the other is dark — and the monitor
   prints a line at each swap.

## If it doesn't blink

| Symptom | Usual cause |
|---|---|
| neither LED does anything | sketch didn't upload — check board and port, retry the upload |
| onboard blinks, yours never lights | LED backwards (try it reversed — harmless), or the wire isn't on D10 |
| yours glows dimly all the time | wired to 3V3 instead of D10, or a loose jumper floating the pin |

## Quirks worth knowing

- **Pads vs GPIOs:** the board prints D10 on the pad, but code needs the
  chip's number — D10 is GPIO 9, which is why the sketch says `EXT_LED_PIN 9`.
- **The onboard LED is active low:** LOW lights it, HIGH puts it out. The
  sketch hides this in a helper; it bites everyone exactly once.
- On the full robot, D10 is the speaker's I2S data line (and D8/D9 its
  clocks). Fine here on a bare board — just move the LED elsewhere before
  wiring the speaker.
- `BatteryBlink` is this sketch's grown-up sibling — the same alternating
  idea plus reset diagnostics, for checking the board runs off its battery.
