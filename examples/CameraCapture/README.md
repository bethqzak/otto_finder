# CameraCapture — setting up the camera

Takes a photo every two seconds and prints its size and capture time. It
proves the camera works; to actually *see* pictures, do
[`CameraDashboard`](../CameraDashboard/) next — it serves a live feed to
your browser.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings. This file is just the
component.

## What you need

- XIAO ESP32S3 **Sense** — the camera (an OV2640) comes on the Sense
  expansion board, connected by a short ribbon cable. No wiring, no extra
  parts.

Two mechanical checks before blaming software:

- the **Sense board** must be pressed home evenly onto the XIAO's two
  board-to-board connectors;
- the **ribbon cable** must be latched in the camera connector — the little
  dark bar flips up, ribbon slides in contacts-down, bar presses back down.
  A ribbon that looks in but isn't latched is the classic "init failed".
- the lens has a protective film on it when new. Peel it, or every photo is
  a blur.

## Library

None to install — the camera driver ships inside the ESP32 board package,
and the pin map (`camera_pins.h`) comes with this library.

## Board settings — one is critical

**Tools → PSRAM → OPI PSRAM.** This is *the* camera setting. Photos are far
too big for the chip's ordinary RAM, so they live in the board's extra
memory chip (PSRAM) — which ships **disabled**, and the init failure you get
without it never mentions memory. The sketch checks and tells you plainly,
but only if it gets far enough to run.

Everything else is the standard setup from
[TUTORIAL.md](../../TUTORIAL.md) §6.

## Run it

1. **File → Examples → OttoFinder → CameraCapture**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. One line every two seconds:

```text
800x600  33421 bytes  87ms  ok
800x600  35112 bytes  62ms  ok
```

The byte count wandering between frames is normal — JPEG spends more bytes
on detailed scenes, so point it at different things and watch the number
move. That wobble is itself proof you're getting real photos.

## If it fails

| Serial says | Fix |
|---|---|
| `no PSRAM` | Tools → PSRAM → OPI PSRAM, upload again |
| `camera init failed: 0x...` | Sense board or ribbon cable not seated — reseat both, press reset |
| `capture failed` repeatedly after a good start | power or heat — try a better USB cable/port; the camera is the hungriest part on the board |
| `BAD FRAME` | frames arriving corrupted — usually the ribbon cable half-latched |

## Quirks worth knowing

- **The camera owns LEDC timer 0** — it generates its 20MHz clock there. The
  servo library also grabs timers starting at 0 unless told otherwise, so
  any sketch with both **must** call `ESP32PWM::allocateTimer(1)`, `(2)`,
  `(3)` before attaching servos, or the fourth servo silently kills the
  camera clock. `ServoSweep` shows the habit.
- **Warm-up frames:** the sensor needs a few frames to settle its exposure,
  so the first photo after boot often looks dark or washed out. Sketches
  that show the image discard the first few frames for exactly this reason;
  this one doesn't bother, since it never shows you the image.
- **Always return the frame buffer.** `esp_camera_fb_get()` lends you the
  photo's memory; `esp_camera_fb_return(fb)` gives it back. Forget it and
  capture stops working after the first frame or two — the single most
  common camera bug.
- The camera uses many GPIOs internally (the ribbon carries 8 data lines
  plus clocks) but they're all inside the Sense board — the pad rows stay
  free.
