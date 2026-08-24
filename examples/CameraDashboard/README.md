# CameraDashboard — the camera feed in your browser

The board joins your WiFi and serves a small web dashboard: a live camera
feed refreshing several times a second, with a status line (frame rate,
WiFi signal, uptime) underneath. Nothing runs on your PC — the page itself
lives inside the sketch and is served by the board.

This is the first WiFi sketch, and the bridge between the basic examples
and the full `OttoFinder`. Do [`CameraCapture`](../CameraCapture/) first:
it proves the camera alone, so if this sketch misbehaves you know to
suspect the network half.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first.

## What you need

- XIAO ESP32S3 **Sense** with the camera ribbon latched — same as
  `CameraCapture`, and its [README](../CameraCapture/README.md) has the
  mechanical checklist.
- A **2.4GHz WiFi network** and its password. The ESP32 cannot see
  5GHz-only networks at all.
- A phone or PC **on that same network** to view the page.

## Setup — two lines to edit

Open the sketch and put your network name and password in:

```cpp
#define WIFI_SSID "your-network-name"
#define WIFI_PASS "your-network-password"
```

Already made `src/wifi_config.h` for the full `OttoFinder`? Then there's
nothing to edit — the sketch finds and uses it automatically, and the two
lines above are ignored.

## Library

None to install — WiFi, the web server and the camera driver all ship
inside the ESP32 board package.

## Board settings

**Tools → PSRAM → OPI PSRAM** — the camera cannot start without it, same
as `CameraCapture`. Everything else is the standard setup from
[TUTORIAL.md](../../TUTORIAL.md) §6.

## Run it

1. **File → Examples → OttoFinder → CameraDashboard**, Upload.
2. **Tools → Serial Monitor**, 115200 baud. Watch for:

```text
=== camera dashboard ===
camera up
joining "your-network" ....
connected - open http://192.168.1.42 in your browser
```

3. Open that address in a browser on the same network. Live picture, and a
   green status line ticking underneath.

## If it fails

| Symptom | Fix |
|---|---|
| `no PSRAM` | Tools → PSRAM → OPI PSRAM, upload again |
| `camera init failed: 0x...` | Sense board or ribbon not seated — see the [CameraCapture README](../CameraCapture/README.md) |
| dots forever after `joining` | wrong SSID/password, or a 5GHz-only network — the ESP32 only speaks 2.4GHz |
| connected, but the page never loads | viewer on a different network (guest WiFi and phone hotspots count as different), or the router has "AP/client isolation" on |
| picture loads once, then freezes | WiFi hiccup — the page retries by itself within a second; persistent freezes usually mean weak signal (check the dBm in the status line: closer to 0 is better, −80s is poor) |
| low frame rate | normal for SVGA over WiFi (3–6 fps is typical); drop `frame_size` to `FRAMESIZE_QVGA` for a faster, smaller feed |

## How the "video" works

There is no video stream. The page's JavaScript asks the board for one
JPEG (`/jpg`), and the instant it arrives asks for the next — a fast
slideshow, pulled by the browser rather than pushed by the board. It's the
simplest live feed that can work, it recovers from dropped frames on its
own, and several viewers can watch at once (sharing the frame rate
between them). The full `OttoFinder` works the other way around — the
board pushes frames out to the Python server — but the camera code in the
middle is exactly the same.

## Quirks worth knowing

- **The camera owns LEDC timer 0** — any sketch adding servos to this one
  must call `ESP32PWM::allocateTimer(1)`, `(2)`, `(3)` before attaching
  them, or the fourth servo silently kills the camera clock.
- **The WiFi radio's power-save adds lag.** The sketch calls
  `WiFi.setSleep(false)` — without it every request waits out a radio nap
  and the feed visibly stutters.
- **The first frames after boot are dark** while auto-exposure settles;
  the sketch takes and discards four before serving anyone.
- **WiFi + camera is the hungriest combination** this side of the full
  robot. If the board resets when the feed starts, suspect the USB cable
  or port before the code.
