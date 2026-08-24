# What we changed in the Otto library

`src/Otto.{h,cpp}` and `src/Oscillator.{h,cpp}` are a vendored, modified copy of
[OttoDIYLib](https://github.com/OttoDIY/OttoDIYLib) **13.0.0**, GPL-3.0. This
file is the complete list of divergences.

Read it before pulling in a newer upstream release. Three of the changes below
are bug fixes to the motion code, and taking a clean upstream copy would put the
old behaviour back — each defect is invisible in a diff and only visible on a
floor.

## Why it is vendored at all

The gait code is substantially rewritten, so this copy *is* the library — the
sketches get it from `src/` in this folder, not from the registry.

**Do not also install `OttoDIYLib` from Library Manager.** Both ship an
`Otto.h`, and with both in `Documents/Arduino/libraries` the IDE resolves
`#include <Otto.h>` to whichever it finds first. When it picks upstream, you get
a build that succeeds and a robot that walks with the old jerky gait — no error
anywhere. If Otto's walk suddenly regresses, check your libraries folder before
you check your trims.

## 1. Motion fixes

These are the reason the library is forked rather than merely configured.

### `moveServos()` stalled, then snapped

Upstream added a **float** increment to the servo's **int** position every 10ms:

```cpp
for (int i = 0; i < 4; i++) increment[i] = (servo_target[i] - servo[i].getPosition()) / (time / 10.0);
for (int iteration = 1; millis() < final_time; iteration++) {
  for (int i = 0; i < 4; i++) servo[i].SetPosition(servo[i].getPosition() + increment[i]);
```

Any move slower than one degree per tick truncated to zero. The servos sat
still for the entire "smooth" move, and then a catch-up loop slammed all four to
the target in a single frame.

The 500ms `home()` after every hunt step is exactly such a move — roughly 30
degrees over 50 ticks is 0.6 deg/tick, truncated to nothing. **Every home was a
snap.**

Now each frame's position is computed in float from elapsed time against the
recorded start pose, so the interpolation cannot truncate.

### Gait cycles never completed

Upstream drove the oscillator from `Oscillator::refresh()`, which advanced its
own phase accumulator by `2*pi/_numberSamples` whenever more than
`_samplingPeriod` (30ms) had passed. Two problems compounded:

- `_numberSamples = _period / _samplingPeriod` was **integer** division, so a
  nominal 1000ms period became 33 samples — and 33 steps of `2*pi/33` is a full
  turn only if each step really is 30ms, which it is not.
- The 30ms sampling period is not a multiple of the servo's own 20ms frame, so
  the phase stepped coarsely against the hardware.

Every gait finished about 1% short of a full cycle, cut off mid-swing, and
`home()` then yanked the servos in from a different pose each time.

`oscillateServos()` now derives the phase from `millis()` directly, writes on a
20ms servo frame, and explicitly writes the end-of-cycle phase as its last act —
so whole cycles chain seamlessly and always end where the next one begins.

### Every walk and turn opened with a jolt

The gait sine starts each foot at its phase offset — 16 to 24 degrees off
centre, not at centre — and upstream commanded that in a single servo frame. The
result was a whole-body jolt at the start of every walk and turn.

`runGait()` now eases into the gait's opening pose over 150ms first. This is
free when identical gaits chain back to back, because `moveServos()` returns
immediately when the servos are already at the target.

## 2. New capabilities

### Per-servo direction flip — `setInvert()`, `Oscillator::setReversed()`

This Otto's legs are not a mirrored pair; one ankle servo is mounted the
opposite hand to a stock build.

It matters because of how the walk works. The ankles roll *together in the
world* to lean the body onto one foot, so the unweighted foot can swing. If one
ankle servo is mirrored, the same command rocks the two feet in opposite
directions — one heel down, the other toes up — and Otto never actually
unweights either foot. He rocks in place, or drags forward regardless of the
commanded direction.

The flip is applied in `Oscillator::write()`, at the last moment before the
hardware (`command = 180 - command`), so the gait maths, posed moves and the
gait entry pose all agree about which way is which. `position()` reports the
logical angle, unflipped.

Note that flipping a servo also mirrors its trim, so that joint must be
re-trimmed afterwards.

### Runtime gait tunables — `setGait()`, `setTurnBias()`

Upstream hardcodes the walk and turn amplitudes:

```cpp
int A[4] = {30, 30, 20, 20};
int O[4] = {0, 0, 4, -4};
```

Those suit a bare Otto. This one carries a camera, an LCD and a speaker, and a
nose-heavy robot drags its feet in arcs instead of stepping unless the foot roll
is big enough to genuinely unweight the swinging foot. Symptoms of too little
roll: backward walks forward, and turns twist without rotating.

`setGait(hipSwing, footRoll, footLift, turnBias)` makes all four settable at
runtime. `OttoLegsCalibrate` tunes them live against a real floor and saves them to NVS,
where the finder reads them at boot — so a gait tuned once survives every
reflash of either firmware.

`setTurnBias(left, right)` splits the turn bias per direction, for a body that
turns one way better than the other.

### `home()` takes a duration

Upstream's `home()` is a fixed 500ms. It now takes a period, defaulting to 500.
The hunt uses `home(300)`: a gait cycle already ends near neutral, and this runs
after every step, so its dead time is paid a dozen times over per hunt.

## 3. Removals

Deleted outright, because this build has no hardware for them and unreachable
code in a template is worse than no code:

| Removed | Why |
|---|---|
| `Otto_sounds.h`, `_tone()`, `bendTones()`, `sing()` | Buzzer-driven. There is no buzzer — audio goes through an I2S DAC. Arduino `tone()` emits PWM on a GPIO and cannot reach it. |
| `Otto_matrix.{h,cpp}`, `Otto_mouths.h`, `initMATRIX()`, `putMouth()`, `setLed()`, `writeText()` | MAX7219 LED matrix. Not fitted; the face is on a 16x2 LCD instead (`src/face.h`). |
| `Otto_gestures.h`, `playGesture()` | Every gesture is a composite of the sounds and matrix calls above. |
| `SerialCommand.{h,cpp}` | Bluetooth serial command parsing. Nothing in this project included it, and it dragged in `EspSoftwareSerial`. |
| `saveTrimsOnEEPROM()`, `init(..., load_calibration, ...)`, `#include <EEPROM.h>` | Calibration lives in NVS via `Preferences`, not raw EEPROM. The EEPROM path read a region nobody had called `begin()` on. |
| `init(..., int Buzzer)` | See below. |
| `enableServoLimit()`, `disableServoLimit()`, `Oscillator::SetLimiter()` | Never enabled by anything here, so `_diff_limit` was always 0 and the branch in `write()` was dead. |
| `Oscillator::refresh()`, `next_sample()`, `SetT()`, `Stop()`, `Play()`, `Reset()` | The accumulator path they belong to was replaced by clock-driven phase. See above. |
| `SMALL` / `MEDIUM` / `BIG` macros | Unused. |

### The dummy buzzer pin is gone, and that removes a real trap

Upstream `Otto::init()` takes a buzzer pin and calls `pinMode()` on it
unconditionally. With no buzzer fitted, it had to be pointed at *some* harmless
pad — and pointing it at the wrong one was a live hazard: D8 is the speaker's
bit clock, and `Otto.init()` would quietly reconfigure it as a plain output,
giving a dead DAC with nothing in any log to explain it.

`init()` now takes the four servo pins and nothing else. D7 is free again.

### A gotcha that no longer exists

`Otto_mouths.h` used to `#define` the lowercase word `otto` as `4`, so
`Otto otto;` compiled to `Otto 4;`. That header is gone, so the instance may now
be called whatever you like. It is still `bot` in this project.

## 4. Renames

Upstream's identifiers are terse and positional. Everything here is spelled out,
since the whole point of a template is that someone else can read it.

| Upstream | Here |
|---|---|
| `init(YL, YR, RL, RR, load_calibration, Buzzer)` | `init(leftLegPin, rightLegPin, leftFootPin, rightFootPin)` |
| `setTrims(YL, YR, RL, RR)` | `setTrims(leftLeg, rightLeg, leftFoot, rightFoot)` |
| `_moveServos(time, servo_target[])` | `moveServos(durationMs, targets[])` |
| `_moveSingle(position, servo_number)` | `moveSingleServo(servoIndex, degrees)` — **note the argument order is swapped** |
| `_execute(A, O, T, phase_diff, steps)` | `runGait(amplitudeDeg, offsetDeg, periodMs, phaseOffset, steps)` |
| `getRestState()` / `setRestState()` | `isResting()` |
| `T` (everywhere) | `periodMs` |
| `h` (dance moves) | `heightDeg` |
| `servo[0..3]` | `servo[SERVO_LEFT_LEG]` … `servo[SERVO_RIGHT_FOOT]` |
| `Oscillator::SetA/SetO/SetPh/SetTrim/SetRev` | `setAmplitude` / `setOffset` / `setPhaseOffset` / `setTrim` / `setReversed` |
| `Oscillator::SetPosition/getPosition` | `setPosition` / `position` |
| `Oscillator::WritePhase` | `writeAtPhase` |

Otto's own `YL`/`YR`/`RL`/`RR` naming survives in exactly one place: the **NVS
keys**, because changing them would orphan the calibration already stored on
every board. `Y` is yaw (the hips), `R` is roll (the ankles).

The public gait vocabulary keeps upstream's names — `walk`, `turn`, `jump`,
`bend`, `shakeLeg`, `updown`, `swing`, `tiptoeSwing`, `jitter`,
`ascendingTurn`, `moonwalker`, `crusaito`, `flapping` — so Otto's own
documentation and community examples still apply.

## 5. Unrelated: the ESP32Servo pin

Not a change to the Otto library, but it lives with these and will bite anyone
who bumps versions.

`madhephaestus/ESP32Servo` is **pinned to 3.0.9**, the last LEDC-only release.
From 3.1.x the library prefers the S3's MCPWM peripheral, and its pin routing
picks the output signal by MCPWM *unit* where it must be picked by *timer*
(`ESP32PWM::attachPin`). Servos three and four then get their pins wired to
timer 0's outputs, cloning servos one and two, while their own commands go to
outputs that reach no pin.

On this robot that made both feet mirror the legs and ignore every command of
their own — which looks exactly like a mechanical fault.
