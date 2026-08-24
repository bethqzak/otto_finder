# MicLevel — setting up the microphone

Shows a live sound-level bar in the Serial Monitor from the built-in PDM
microphone. Talk and the bar jumps; go quiet and it falls back.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings. This file is just the
component.

## What you need

- XIAO ESP32S3 **Sense** — specifically the Sense expansion board clipped
  onto the XIAO's top. The microphone is the tiny hole on that board (near
  the camera connector). No wiring, no extra parts.

Seating matters: the Sense board connects through two small
board-to-board connectors. Press it home evenly at both ends until it sits
flat — a half-seated board is the number one cause of "the mic is dead".

## Library

None to install — the I2S driver that reads the mic ships inside the ESP32
board package.

## Board settings

The standard ones from [TUTORIAL.md](../../TUTORIAL.md) §6. (This sketch
doesn't need PSRAM itself, but leave it on — the camera does.)

## Run it

1. **File → Examples → OttoFinder → MicLevel**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. Ten bars a second:

```text
[#.......................................] peak   180   <- quiet room
[############............................] peak  1400   <- talking
[########################################] peak  9000   <- clap
```

## If the bar misbehaves

| Symptom | Usual cause |
|---|---|
| flat bar even when you talk | Sense board not seated — press it home and reset |
| "read failed - no data" | same, or something else already claimed I2S unit 0 in a sketch you modified |
| bar always full | electrical noise — try a different USB port or cable |
| bar jumps with no sound in the room | it's hearing something real: fans, USB power noise through the desk, your typing. Peaks under ~300 are ambient |

## Quirks worth knowing

- **PDM, not analogue.** This mic outputs a digital pulse stream (PDM), read
  by the ESP32's I2S peripheral — `analogRead()` can see nothing here, and
  no analogue mic tutorial applies. The chip does the decoding; the sketch
  receives ready-made 16-bit samples.
- **This uses the legacy ESP-IDF I2S driver** (`driver/i2s.h`) — written on
  ESP32 core 2.0.17, where no alternative existed. On core 3.x it compiles
  with deprecation warnings but **audio did not work on 3.x when we tried
  it**; if the mic reads silence, check your core version in Boards Manager
  before suspecting the mic. Run-tested on **2.0.17**.
- **The samples ride on a DC offset** — every reading is shifted a constant
  amount from zero, which is normal for PDM mics. The sketch measures and
  subtracts it; skip that step and quiet rooms look loud.
- The mic is on I2S unit 0; the speaker uses unit 1 — both can run in one
  sketch.
- **Mic clock and data are on GPIO 42/41**, wired inside the Sense board.
  They're not on the pad rows, and nothing else can use them while the mic
  is up.
