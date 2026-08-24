# Getting started — this repo, the Arduino IDE and the XIAO ESP32S3 Sense

A from-zero walkthrough: install the IDE, teach it about the board, install
this repo as a library, and get your first sketch running. Then work through
the [examples](#8-the-examples-in-what-order) one component at a time.

Done Arduino setup before? The README's
[Quick start](README.md#quick-start) is the short version. The
**[quirks list](#9-quirks-and-gotchas)** at the end is worth reading either
way.

## 1. What you need

**The board.** A **Seeed Studio XIAO ESP32S3 Sense** — the thumb-sized XIAO
ESP32S3 plus the **Sense expansion board** that clips onto its top and carries
the camera and microphone. Clip it on before you start.

**A USB-C data cable** (included in the kit). If the board lights up but no
port ever appears, suspect the cable first.

**Header pins may need soldering first.** The XIAO usually ships with its
header pins loose in the bag, and some modules (the DAC, the amp) arrive the
same way. If the pins aren't already attached, solder them on before you start
— jumper wires need something to grip. Never soldered? Get someone who has to
show you the first one.

**Per component** — each is optional; every basic example needs only its own
hardware:

| Component | Parts |
|---|---|
| Servo | SG90 micro servo (Otto uses four; one is enough to start) |
| LCD | 16x2 character LCD with I2C built in — four pins (GND, VCC, SDA, SCL) out the side |
| Speaker | ES7148 I2S DAC module + PAM8403 amplifier + small speaker |
| Microphone | nothing — built into the Sense board |
| Camera | nothing — built into the Sense board |

Plus jumper wires. Each example folder has a `README.md` with the exact
wiring.

## 2. Install the Arduino IDE

Download the Arduino IDE (2.x) from
[arduino.cc/en/software](https://www.arduino.cc/en/software). A "sketch" is
Arduino's word for a program.

## 3. Teach the IDE about the ESP32

The XIAO's brain is an ESP32-S3 by Espressif, which the IDE doesn't know out
of the box:

1. **Tools → Board → Boards Manager**.
2. Search `esp32`.
3. Install **esp32 by Espressif Systems** (not "Arduino ESP32 Boards"). It's
   a big download.

Version: **2.0.17** is the safe choice — everything in this repo was
hardware-tested on it. Pick it from the version dropdown next to the Install
button. The latest (3.x) compiles and you can try it, but audio broke on 3.x
when we tried it — if anything misbehaves, especially sound, come back here
and install 2.0.17 before debugging further. Details in the
[quirks](#9-quirks-and-gotchas).

## 4. Install the libraries

**Sketch → Include Library → Manage Libraries**, then install:

| Library | Version | Needed by |
|---|---|---|
| `ESP32Servo` by Kevin Harrington | **3.0.9 exactly — do not update** | servos |
| `LiquidCrystal_PCF8574` by Matthias Hertel | 2.x | LCD |
| `ArduinoJson` by Benoit Blanchon | 7.x | only the full OttoFinder |

From 3.1.x, ESP32Servo routes some servos' signals to the wrong pins, which
looks exactly like broken hardware — details in
[OTTO_LIB_CHANGES.md](OTTO_LIB_CHANGES.md). If the IDE offers to update it,
say no.

The speaker, microphone and camera need no library installs — their drivers
ship inside the ESP32 board package.

## 5. Install this repo as a library

Open **PowerShell** (Start menu → type `powershell`; not "Command Prompt",
which can't read `$env:` paths) and run:

```powershell
cd $env:USERPROFILE\Documents\Arduino\libraries
git clone https://github.com/bethqzak/otto_finder.git
```

No git? On GitHub, **Code → Download ZIP**, then
**Sketch → Include Library → Add .ZIP Library**.

Restart the IDE. You should now see **File → Examples → OttoFinder**.

(If your sketchbook lives somewhere other than `Documents\Arduino` — check
**File → Preferences → Sketchbook location** — clone into that folder's
`libraries` subfolder instead.)

## 6. Plug in and pick the board settings

1. **Tools → Board → esp32 → XIAO_ESP32S3** (scroll — the list is long).
2. **Tools → Port** — the COM port that appeared when you plugged in. Not
   sure? Unplug, note the list, replug, take the newcomer.
3. Set these three, once — the IDE remembers them:

| Setting | Value | Why |
|---|---|---|
| **PSRAM** | **OPI PSRAM** | The board's extra memory. The camera cannot start without it, and the error doesn't mention memory |
| USB CDC On Boot | Enabled | Makes `Serial` prints go to the USB port |
| Partition Scheme | Default | Plenty of room |

**PSRAM ships disabled — don't skip it.**

## 7. Your first upload

1. **File → Examples → OttoFinder → LcdHello** (or any basic example whose
   hardware you have wired).
2. Click **→ (Upload)**. The first compile takes a few minutes; later ones
   are much faster.
3. On "Done uploading", open **Tools → Serial Monitor** at **115200 baud**.
   The sketch prints what it's doing and what to check if nothing happens.

Serial prints start ~2 seconds after reset — the sketches wait for the USB
link on purpose, so a short silence at boot is normal.

**If the upload fails or the port vanishes:** enter bootloader mode by hand —
hold **B** (BOOT), tap **R** (RESET), release **B** — and upload again. Press
RESET afterwards to start the new sketch.

## 8. The examples, in what order

**Start with the six basic examples.** Each drives one component with no
WiFi and no config, and each folder has a `README.md` of wiring and
troubleshooting:

| Order | Sketch | You'll see |
|---|---|---|
| 1 | [`LedBlink`](examples/LedBlink/) | the onboard LED and one on D10 taking turns |
| 2 | [`ServoSweep`](examples/ServoSweep/) | one servo sweeping side to side |
| 3 | [`LcdHello`](examples/LcdHello/) | text and a ticking counter on the 16x2 |
| 4 | [`SpeakerTone`](examples/SpeakerTone/) | a two-note beep, twice a second |
| 5 | [`MicLevel`](examples/MicLevel/) | a live sound-level bar |
| 6 | [`CameraCapture`](examples/CameraCapture/) | photo stats printed every 2s |

**Then the first WiFi sketch.**
[`CameraDashboard`](examples/CameraDashboard/) (7) joins your network and
serves a live camera feed to your browser — put your WiFi name and password in
the two `#define`s at the top and open the IP it prints.

**Then the robot:**

| Order | Sketch | Does |
|---|---|---|
| 8 | [`OttoLegsCalibrate`](examples/OttoLegsCalibrate/) | set each servo's trim, tune the walk, save to the board. **Once per robot, before any walking** |
| 9 | [`OttoWalk`](examples/OttoWalk/) | all four legs walking on the saved calibration |
| 10 | `OttoFinder` | the complete product: voice, camera, hunt, dashboard |

(`BatteryBlink` is a tiny extra for checking the board runs off its battery.)

`OttoFinder` is the only sketch needing config: copy
`src/wifi_config.example.h` to `src/wifi_config.h` in the library folder and
fill in your network details. It also needs the Python server on your PC —
see the [README](README.md#quick-start).

## 9. Quirks and gotchas

True but not obvious. The component READMEs repeat the ones that apply to
them.

**Sound goes through the ESP32's I2S driver — the legacy one.** `tone()` and
piezo tricks don't apply: the DAC and PDM mic both speak I2S, driven by
`driver/i2s.h` from the board package. It's the *legacy* ESP-IDF driver
because this code was written on core 2.0.17. On core 3.x it's deprecated but
present: it compiles (ignore the warnings) but **audio did not work on 3.x
when we tried it**. If sound misbehaves, check which esp32 version you have
installed (**Tools → Board → Boards Manager**) *before* touching the wiring —
core **2.0.17** is the known-good. The modern replacement is `ESP_I2S`.

**PSRAM ships turned off.** Tools → PSRAM → OPI PSRAM, or the camera fails at
init with an error that never says "memory".

**ESP32Servo must be exactly 3.0.9.** Newer versions mis-route servo signals;
it presents as a mechanical fault.

**The camera owns LEDC timer 0.** ESP32Servo grabs timers from 0 unless told
otherwise, and the fourth servo silently steals the camera's clock. Any sketch
mixing servos with the camera must call `ESP32PWM::allocateTimer(1)`, `(2)`,
`(3)` before attaching servos — `ServoSweep` and `OttoLegsCalibrate` show the
habit.

**Every pad can do PWM.** No special `~` pins like a classic Arduino: the
ESP32's PWM generators (LEDC) route to any pad, so a servo works anywhere.
What runs out is the generators' timers, not the pins — see above.

**Pad labels are not GPIO numbers.** The pads read D0–D10, but code needs the
chip's GPIO numbers (D0 is GPIO 1, D4 is GPIO 5, D8 is GPIO 7…). Every
sketch's `#define`s carry both.

**The speaker DAC's SCK pin goes to GND**, not to the board. The ES7148 makes
its own master clock from the bit clock, cleaner than the ESP32 can at this
sample rate — a driven master clock is audibly crackly.

**The LCD wants 5V.** Below that the module can't develop its contrast
voltage: bus works, backlight lights, screen blank. There's no contrast
potentiometer to compensate with — the 3V3 pin and a 3.7V LiPo are both too
low, so power it from the 5V pad (VUSB). Details in the
[LcdHello README](examples/LcdHello/README.md).

**The 5V pad is only live on USB.** On battery there is no 5V anywhere: the
amp runs quieter and the LCD doesn't work at all (3.7V is too low for it).

**Servos and the LCD fight over USB power.** A servo starting to move gulps
current, the 5V rail dips, and the HD44780 garbles or blanks. Expected on
USB-only power — give the servos their own supply (common ground!) for a full
robot.

**Serial is silent for the first ~2 seconds.** Native-USB serial needs a
moment after reset; the sketches wait it out on purpose.

**Uploads sometimes need the BOOT button.** See step 7.

**Mic and speaker can coexist.** Separate I2S units (mic on I2S0, speaker on
I2S1), so one sketch can use both — the full OttoFinder does.
