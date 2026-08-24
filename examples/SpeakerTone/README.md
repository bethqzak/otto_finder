# SpeakerTone — setting up the speaker, DAC and amplifier

Beeps twice a second through the audio chain: board → I2S DAC → amplifier →
speaker. If you hear the two-note beep, every link in that chain works.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings. This file is just the
component.

## Why there's a chain at all

The ESP32-S3 can't just drive a speaker. It speaks **I2S** — a digital audio
protocol — to a **DAC** (digital-to-analogue converter, here an ES7148),
which produces a weak audio signal; a **PAM8403 class-D amplifier** then
makes that strong enough to move a speaker cone. This also means the usual
Arduino `tone()` function is no use here — sound goes through the ESP32's
I2S peripheral or not at all. (See the quirks below for which I2S *driver*.)

## What you need

- XIAO ESP32S3 (Sense board can stay on; it isn't used)
- ES7148 I2S DAC module
- PAM8403 amplifier board
- an 8Ω 2W speaker
- jumper wires, and a soldering iron for the speaker if it has bare wires

## Wiring

The digital half — DAC module to the board:

| DAC pin | Goes to | |
|---|---|---|
| BCK | pad **D8** | bit clock |
| LCK | pad **D9** | left/right clock |
| DIN | pad **D10** | the audio data |
| SCK | **GND** | master clock — deliberately grounded, see quirks |
| VCC | pad **5V** | |
| GND | pad **GND** | |

The analogue half — DAC to amp to speaker:

| From | To |
|---|---|
| DAC line out (one channel) | amp input (same channel) |
| DAC analogue **ground** | amp input **ground** — a real wire, not "they share a supply" |
| amp channel + and − | the speaker's two wires |

**Two analogue rules that catch everyone:**

- The **input ground wire is not optional.** An amp input referenced to
  nothing amplifies whatever it picks up — you get loud noise and blame the
  DAC.
- **Neither speaker wire touches ground.** The PAM8403 drives both speaker
  terminals ("bridge-tied"); grounding one side kills the output.

## Library

None to install — the I2S driver ships inside the ESP32 board package.

## Run it

1. **File → Examples → OttoFinder → SpeakerTone**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. A quick low-high "bip-bip" about once a second, forever.

## If it doesn't sound right

| Symptom | Usual cause |
|---|---|
| silence | amp has no 5V, or BCK/LCK/DIN on the wrong pads |
| silence, wiring triple-checked | ESP32 core version — audio needs core **2.0.17**, not 3.x. Check **Tools → Board → Boards Manager**; see [TUTORIAL.md §9](../../TUTORIAL.md#9-quirks-and-gotchas) |
| hiss or buzz, no notes | clocks running but data not landing — two of BCK/LCK/DIN swapped |
| harsh, distorted notes | too loud for the supply — lower `AMPLITUDE` in the sketch |
| crackle that changes when you wiggle wires | a bad solder joint on the **analogue** side. Check those joints first, not the code — an intermittent amp input sounds exactly like a software fault and isn't |
| sound from only one channel of the amp | normal — the sketch feeds both, you wired one |

One soldering trap: speaker wire is often **enamelled** — coated in
insulation that looks like bare copper. A joint onto unscraped enamel
conducts when pressed and opens when it cools, which presents as random
crackle. Scrape and tin the wire ends properly.

## Quirks worth knowing

- **SCK to GND is correct, not a bodge.** The ES7148 regenerates its master
  clock internally from BCK, and does it *cleaner* than the ESP32 can supply
  at this sample rate — a driven master clock is audibly crackly. Ground it
  and let the DAC do its thing.
- **This uses the legacy ESP-IDF I2S driver** (`driver/i2s.h`), because the
  code was written on ESP32 core 2.0.17 where no alternative existed. On
  core 3.x it's deprecated-but-present: it compiles with warnings, but
  **audio did not work on 3.x when we tried it**. All audio here was
  run-tested on **2.0.17** — check your core version in Boards Manager
  before blaming the wiring.
- **Quieter on battery is normal.** The 5V pad is USB-fed, so on battery the
  amp runs from the 3.7V cell — roughly half the speaker power. Resist
  turning `AMPLITUDE` up to compensate; a marginal supply gives you crackle,
  not volume.
- The speaker uses I2S unit 1; the microphone uses unit 0 — they can run in
  the same sketch without touching each other.
