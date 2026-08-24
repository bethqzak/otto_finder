# Otto object finder

A talking, walking object finder built on an [Otto DIY](https://www.ottodiy.com/)
robot and a Seeed XIAO ESP32S3 Sense.

Say **"find me a coffee mug"**. Otto records you, takes a photo, and sends both
to a Python server on your PC. One Gemini call transcribes the audio and
locates the object in the frame. Otto's eyes turn to it, he says where it is,
and — if you asked him to fetch it — he sweeps the room until he sees it and
walks over.

Open vocabulary: no training, no wake word model, no object classes.

<img src="docs/otto_finder.jpeg" alt="Otto: a 3D-printed biped with 16x2 LCD eyes and a camera in his chest" width="480">

## The hardware hack

This repo is two things: the Otto finder, and a set of small standalone
examples for the XIAO Sense and [the kit](#the-freenove-kit) parts. Three
ways in:

- **Build Otto** — and then mod him: new phrases, new moves, obstacle
  sensing, whatever the room needs.
- **Raid him for parts** — the finder is a worked example of a camera →
  server → vision-model round trip, speech, hands-free listening and a web
  dashboard, all on one small board.
- **Just run the examples** — each one proves a single component in a few
  lines, no WiFi or config for the first six.

Whichever you pick, work through the examples in [bring-up
order](#bring-up-order) first — they show how a sketch builds, uploads and
runs before anything stacks on top, and never flash the finder before
`OttoLegsCalibrate` has set the trims. New to the XIAO or the Arduino IDE
entirely? [TUTORIAL.md](TUTORIAL.md) starts from zero.

There's also a zero-code detour: [ON_DEVICE_AI.md](ON_DEVICE_AI.md) runs a
vision model *on the board itself* with Seeed's SenseCraft — no server, no
sketch, deployed from the browser in about fifteen minutes.

## How it works

```text
   XIAO ESP32S3 Sense                Your PC                     OpenRouter
 ┌────────────────────┐       ┌──────────────────────┐       ┌──────────────────┐
 │ PDM mic  ─ 3s WAV  │       │ FastAPI (app.py)     │       │ gemini-2.5-flash │
 │ OV2640   ─ JPEG    │ ────> │ /locate              │ ────> │ audio + image    │
 │                    │ HTTP  │ /search_step         │ HTTPS │ in ONE call      │
 │ 16x2 LCD ─ eyes    │       │ /command   /say      │ <──── │ {"object": …,    │
 │ I2S DAC  ─ speech  │ <──── │                      │       │  "box_2d": […]}  │
 │ 4 servos ─ legs    │  JSON │ search.py = strategy │       └──────────────────┘
 └────────────────────┘       └──────────────────────┘
```

The board is a smart sensor, not the brain: it captures, displays and moves.
All intelligence and search strategy live in Python, so behaviour changes
without reflashing.

The server reduces Gemini's box to a `zone` — `left`, `centre` or `right` —
and that one field drives the eyes, the speech and the turns.

## What you need

### Hardware

| Part | Notes |
|---|---|
| Seeed XIAO ESP32S3 **Sense** | The Sense expansion board carries the camera, PDM mic and 8MB PSRAM. The plain XIAO S3 will not work. [Seeed's getting-started guide](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/). |
| Otto DIY body + 4 × SG90 servos | No buzzer, no ultrasonic sensor. [Print files and build instructions](https://www.printables.com/model/31955-otto-diy-build-your-own-robot); [more Otto designs](https://www.printables.com/@hprobots/models). |
| 16x2 HD44780 LCD with built-in I2C (4 side pins) | The face. Optional. |
| ES7148 I2S DAC + PAM8403 amp + 8Ω 2W speaker | The voice. Optional. |
| A PC on the same WiFi | Runs the server. |
| An [OpenRouter](https://openrouter.ai) API key | A search costs a fraction of a cent. |

The LCD, one of the four servos, and the wiring come in the
[Freenove starter kit](#the-freenove-kit) handed out alongside the XIAO.

**Check for loose headers before anything else.** The XIAO ships with its
header pins in the bag, not on the board, and the DAC and amp modules often
arrive the same way — solder them on first, or there's nothing for the jumper
wires to grip.

### Software

Python 3.11+ and the [Arduino IDE](https://docs.arduino.cc/software/ide/).
New to Arduino or this board? [TUTORIAL.md](TUTORIAL.md) walks the setup from
zero; the firmware step below is the experienced-hands version of the same
thing.

## Quick start

### 1. Get the repo

Shell blocks in this README are **PowerShell** (Start menu → type
`powershell`; not the old Command Prompt). On a Mac the equivalent folder is
`~/Documents/Arduino/libraries` and the venv's Python is `.venv/bin/python`.

Clone into your Arduino libraries folder — the same copy serves as the
Arduino library and the server:

```powershell
cd $env:USERPROFILE\Documents\Arduino\libraries
git clone https://github.com/bethqzak/otto_finder.git
```

### 2. Server

```powershell
cd $env:USERPROFILE\Documents\Arduino\libraries\otto_finder\server
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
copy .env.example .env
```

Open the new `.env` in any editor and paste your [OpenRouter](https://openrouter.ai)
key over the placeholder — `.env` is gitignored, so the key never lands in a
commit. Then start the server:

```powershell
.\.venv\Scripts\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8000
```

`--host 0.0.0.0` matters — bound to localhost, the board cannot reach it.

Prove the vision half before touching hardware:

```powershell
.\.venv\Scripts\python.exe locate.py photo.jpg "coffee mug"
```

That writes an annotated frame to `captures/`. Open `http://localhost:8000/`
while Otto is running to watch captures live.

### 3. Firmware

Restart the IDE so it finds the clone — the sketches appear under
**File → Examples → OttoFinder**.

In Boards Manager (**Tools → Board → Boards Manager**):

- **esp32 by Espressif Systems 2.0.17** — pick the version in the dropdown;
  audio broke on core 3.x when we tried it.

In Library Manager (**Sketch → Include Library → Manage Libraries**):

- **`ESP32Servo` 3.0.9 exactly** — never update: from 3.1.x servos three and
  four's pins carry copies of servos one and two's signals while their own
  commands go nowhere, see [OTTO_LIB_CHANGES.md §5](OTTO_LIB_CHANGES.md).
- `LiquidCrystal_PCF8574` 2.x
- `ArduinoJson` 7.x

Then the board settings:

- **Tools → Board → esp32 → XIAO_ESP32S3**
- **Tools → PSRAM → OPI PSRAM** — the camera cannot start without it, and the
  error never mentions memory.
- **Tools → USB CDC On Boot → Enabled**

```powershell
cd $env:USERPROFILE\Documents\Arduino\libraries\otto_finder
copy src\wifi_config.example.h src\wifi_config.h
```

Fill in your SSID, password and your PC's LAN address. Open
**File → Examples → OttoFinder → OttoFinder**, pick your board and port,
Upload. Serial Monitor at 115200. The LCD shows the board's IP at boot — open
it in a browser for the dashboard.

### Bring-up order

Each example sketch proves exactly one thing, so a failure has exactly one
possible cause. On a new build, work through them in the order
[TUTORIAL.md §8](TUTORIAL.md#8-the-examples-in-what-order) lists — LED,
servo, LCD, speaker, mic, camera, then WiFi, then the robot sketches — before
flashing the finder.

**Calibrate with `OttoLegsCalibrate` before flashing the finder.** Trims live
in NVS on the chip and read zero on a fresh board. A hunt on untrimmed legs
veers, and a veering sweep looks exactly like a bad search strategy.

## Using it

**Hands-free.** While idle, Otto listens. An RMS gate on the mic decides
something was said; `/command` transcribes the clip and classifies the intent
in one call.

| Say | He |
|---|---|
| "where is the pen" | Points his eyes at it and says where it is |
| "find me a pen" / "go get the ball" | Sweeps the room and walks to it |
| "do a dance" | Dances |
| "stop" | Stops |

Anything else classifies as `none` and he goes back to listening.

**Browser.** The board's IP serves a live view, text search, hunt controls,
manual driving, the returned box drawn over the analysed frame, and a rolling
log — debuggable with no serial cable.

**Serial.** Enter records a voice search; a typed name searches by text.
Commands start with `/`:

| Command | Does |
|---|---|
| `/hunt` / `/hunt coffee mug` | Ask out loud, or by name, then go and find it |
| `/stop` | Stop hunting, stand still |
| `/say <text>` | Say something out loud |
| `/dance` | Dance |
| `/ears` | Hands-free listening on/off |
| `/vad N` | Speech gate level. Bare `/vad` reads it back |
| `/settle N` | Wait N ms after a move before capturing |
| `/turn L R` | Turn bias per side; smaller is sharper, 0 pivots |
| `/home /fw /bw /tl /tr /relax` | Drive by hand |
| `+` / `-` | Mic gain |

Everything tunable is saved to NVS as you set it.

## Wiring

The camera, mic and PSRAM are on the Sense expansion board and never touch the
header. The full pad map is in
[docs/XIAO_ESP32-S3_front_pinout.png](docs/XIAO_ESP32-S3_front_pinout.png).

| Pad | GPIO | Use |
|---|---|---|
| D0 | 1 | Right leg servo (yaw) |
| D1 | 2 | Right foot servo (roll) |
| D2 | 3 | Left foot servo (roll) |
| D3 | 4 | Left leg servo (yaw) |
| D4 | 5 | I2C SDA — LCD |
| D5 | 6 | I2C SCL — LCD |
| D6 | 43 | spare |
| D7 | 44 | spare |
| D8 | 7 | I2S BCLK — speaker BCK |
| D9 | 8 | I2S LRCK — speaker LCK |
| D10 | 9 | I2S DOUT — speaker DIN |

The speaker's **SCK goes to GND**, not to a pad. A driven master clock is
audibly crackly — 4.096MHz isn't an integer division of the 160MHz root clock,
so without APLL the driver approximates it and the DAC locks onto the jitter.
The DAC's own PLL off BCK does better, and it frees a pad.

D6 and D7 are UART0, but `ARDUINO_USB_CDC_ON_BOOT=1` puts `Serial` on native
USB, so both are ordinary GPIOs.

## Traps

Each of these fails in a way that points at the wrong component. The
board-and-IDE-level quirks — PSRAM, the LCD's 5V need, audio on core 3.x,
BOOT-button uploads — live in
[TUTORIAL.md §9](TUTORIAL.md#9-quirks-and-gotchas); these are the
finder-specific ones.

**LEDC timers, not pads, are the scarce resource.** The camera generates XCLK
on LEDC timer 0; ESP32Servo allocates timers from 0 upwards unless told
otherwise, so the servos quietly take the camera's clock — and it presents as
a *camera* fault. `ESP32PWM::allocateTimer(1)`, `(2)`, `(3)` before
`Otto.init()` leaves timer 0 alone; this is why `setupLegs()` runs *after*
`setupCamera()`. Arduino `tone()` also defaults to LEDC channel 0.

**Turn WiFi modem sleep off *after* association.** It caps the link below the
32KB/s a 16kHz phrase plays at, so speech stutters and uploads crawl. Set
before `WiFi.begin()` it silently doesn't stick. `setupWiFi()` sets it once
connected and logs `power save off` or `power save ON - link will be slow` —
check that line before believing any timing.

**The Otto library here is not stock OttoDIYLib — don't install the upstream
one too.** `src/Otto.{h,cpp}` and `src/Oscillator.{h,cpp}` are a modified
OttoDIYLib 13.0.0: three motion bugs fixed, per-servo direction flips, runtime
gait tuning, a variable-duration `home()`, renamed API, and the
buzzer/LED-matrix/EEPROM code removed —
[OTTO_LIB_CHANGES.md](OTTO_LIB_CHANGES.md) is the complete list. With upstream
installed alongside, the IDE may pick its `Otto.h`: clean build, jerky gait,
no error anywhere.

**Gemini occasionally invents a box** for an object that isn't there. The
`found` and `confidence` fields plus the saved annotated captures are the
mitigation. Don't trust `low`.

## Tuning the walk

This Otto carries a camera, an LCD and a speaker, and a nose-heavy robot drags
its feet in arcs unless the foot roll genuinely unweights the swinging foot.
All fixes are live in `OttoLegsCalibrate`:

| Symptom | Fix |
|---|---|
| Feet drag; backward walks *forward*; turns twist without rotating | More foot roll (`t`), more lift (`y`), slower period (`8`) |
| Turns are weak | Less turn bias (`o`), down to `0` for a pivot |
| Both feet rock in place instead of leaning | One ankle servo is mirrored. Flip it (`#` or `$`), then press `w` |
| Hips scissor, toes pinching in and out | Flip a leg (`!` or `@`) |

Press `w` (sway) to test ankle direction: he should *lean* side to side with
both feet flat. Flipping a servo mirrors its trim, so re-trim that joint.

Trim the legs with Otto standing, but **lift him off the floor to trim the
feet** — a loaded ankle stalls the servo and the keypresses look dead. A trim
past about 10 means that happened; press `c` and redo the pair.

## How the hunt works

Strategy is in [server/search.py](server/search.py), tunable without
reflashing. Each step: stop, settle, discard 3 exposure frames, capture, POST
to `/search_step`, obey. One step per pass through `loop()` — never inside a
web handler, or Stop couldn't interrupt.

| Situation | Action |
|---|---|
| Not found | `turn_left`, always the same way — turning back re-searches covered ground |
| 24 fruitless turns | `give_up` — about a full circle |
| Found, zone left / right | `turn_left` / `turn_right` |
| Found, zone centre | `forward` |
| Box taller than 55% of the frame | `arrived` |
| 25 forward steps without arriving | `give_up` |

Arrival is judged on box *height*, not area: a wide object stays wide at any
distance but only gets tall as you close in. A sighting resets the sweep
counter.

**Transcribe once, then search on text.** The first step of a voice hunt sends
the WAV; the server remembers the object name and every later step sends it as
a text field — a tenth of the payload, no transcript drift. The board re-sends
the name each step, so a server restart mid-hunt doesn't strand it.

## Repository layout

```text
library.properties      Makes the repo an Arduino library
src/                    The shared library, compiled into every sketch
  Otto.{h,cpp}          Vendored, modified OttoDIYLib - see OTTO_LIB_CHANGES.md
  Oscillator.{h,cpp}    One servo on a sine wave. Also modified
  face.h                Otto's eyes on the 16x2 - 8 CGRAM glyphs per expression
  camera_pins.h         OV2640 pin map for the XIAO S3 Sense
  wifi_config.example.h Copy to wifi_config.h (gitignored) and fill in
examples/               The sketches, one folder each as Arduino requires
  OttoFinder/           The product. Everything above, on one board
  LedBlink/  ServoSweep/  LcdHello/  SpeakerTone/  MicLevel/  CameraCapture/
                        Basic one-component examples - no WiFi, no config,
                        each with a README of wiring and troubleshooting
  CameraDashboard/      Live camera feed served to your browser over WiFi
  OttoLegsCalibrate/    Interactive leg calibration, saved on the board
  OttoWalk/             The four legs walking on that calibration
  BatteryBlink/         Bare-board blink for battery bring-up
server/
  app.py                FastAPI endpoints and the live-captures page
  locate.py             The model call, coordinates, annotation, logging
  search.py             Hunt strategy and all its tunables
  say.py                Text to speech - Edge neural voice, SAPI fallback
TUTORIAL.md             Getting started from zero: IDE, board, the examples
OTTO_LIB_CHANGES.md     Every divergence from upstream OttoDIYLib 13.0.0
```

## Latency

A text search round-trips in 3–12s; most of the variance is OpenRouter and
Gemini. Board-side overhead is a steady ~330ms. Sweep steps use
`gemini-2.5-flash-lite` and VGA frames — "is it visible and which third" is a
simpler question — while one-shot finds keep the full model and XGA for box
quality. Reasoning is disabled in the API call; it saves seconds per call. A
full fruitless circle is two dozen round trips plus two dozen turns: two to
five minutes.

## Known gaps

- **No obstacle sensing.** The ultrasonic sensor was dropped to free pins; the
  25-step forward cap is the only backstop. D6 and D7 are free if you want it
  back — the HC-SR04 needs both, one for TRIG and one for ECHO.
- **Speech needs the server**, so the failure screens that matter most —
  `no wifi`, `server error` — can't speak. Fixed PCM clips in flash would
  cover those.
- **`say.py`'s fallback engine is Windows-only** (SAPI via PowerShell); the
  Edge neural voice is cross-platform.
- **Received WAVs are discarded**, so a suspect transcript can't be replayed.
  Frames are saved; audio isn't.
- **No wake word.** The RMS gate is deliberately dumb — the model decides
  whether the sound meant anything. ESP-SR would cut the calls spent on room
  noise.

## The Freenove kit

Alongside the XIAO, builders receive a
[Freenove ESP32-S3 Camera Board Ultimate Starter Kit](https://www.amazon.com.au/dp/B0BMQ2CPQN).
Otto finder uses its **I2C LCD1602** (the face), an **SG90 servo** (one of the
four Otto needs) and the breadboard, jumper wires and USB cable. Its
**HC-SR04 ultrasonic module** is the natural fix for the obstacle-sensing gap
above — D6 and D7 are free for its TRIG and ECHO. The rest is yours to
experiment with:

- **Board & basics** — ESP32-S3-WROOM camera board (dual-core 240MHz, 8MB
  flash, 8MB PSRAM, WiFi + Bluetooth 5 LE, USB-OTG, camera, microSD slot),
  1GB microSD card + reader, extension/breakout board, breadboard, USB cable,
  jumper wires
- **Output / display** — LEDs (multiple colours), RGB LED, LED bar graph,
  8× WS2812 RGB LED module, 7-segment and 4-digit 7-segment displays,
  8×8 LED matrix, I2C LCD1602
- **Input / sensors** — push buttons, rotary potentiometer, joystick,
  photoresistor, thermistor, DHT11 temperature/humidity, HC-SR501 PIR motion,
  HC-SR04 ultrasonic, MPU6050 accelerometer/gyro, 4×4 matrix keypad,
  IR receiver + remote
- **Motors & drivers** — DC motor, relay, L293D motor driver, SG90-type
  servo, stepper motor with ULN2003 driver board
- **Discrete parts & ICs** — assorted resistors, capacitors, diodes, NPN
  transistors, 74HC595 shift registers, active and passive buzzers, perfboard
  and parts for the two soldering projects (buzzer, flowing-water light)

The kit's camera board is a second, standalone ESP32-S3 — a natural home for
a port of this project.

## Licence

GPL-3.0, inherited from OttoDIYLib. `src/Otto.{h,cpp}` and
`src/Oscillator.{h,cpp}` are derived from
[OttoDIY/OttoDIYLib](https://github.com/OttoDIY/OttoDIYLib) 13.0.0 by the Otto
DIY community — see [OTTO_LIB_CHANGES.md](OTTO_LIB_CHANGES.md) for what was
changed. Otto DIY hardware is CC-BY-SA; if you remix it, keep the same licence
and credit [ottodiy.com](https://www.ottodiy.com/).
