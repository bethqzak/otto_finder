# OttoWalk — the four legs walking together

A short routine on repeat — forward, turns, backward, a little jump — using
the Otto library from this repo's `src/` folder, exactly the way the full
`OttoFinder` walks.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first. And
**run [`OttoLegsCalibrate`](../OttoLegsCalibrate/) before this** — the walk
loads the calibration that sketch saves, and an uncalibrated Otto stands
crooked and walks in a curve.

## What you need

- XIAO ESP32S3 (Sense board can stay on; it isn't used here)
- four **SG90** servos, assembled into Otto's legs and feet
- a 5V supply for the servos (see the power note below)

## Wiring

| Servo | Signal wire to | |
|---|---|---|
| right leg (hip) | pad **D0** | |
| right foot (ankle) | pad **D1** | |
| left foot (ankle) | pad **D2** | |
| left leg (hip) | pad **D3** | |

All four red wires to 5V, all four brown wires to GND.

**Power:** one servo on USB is fine; four walking servos gulp current in
spikes, and USB alone may sag enough to reset the board or garble anything
else on the 5V rail. If Otto stutters or the board reboots mid-step, give
the servos their own 5V supply — and connect that supply's ground to the
board's GND, or nothing works.

## Library

`ESP32Servo` **3.0.9 exactly** (see [TUTORIAL.md](../../TUTORIAL.md) §4 for
why), plus this repo itself — the Otto walking engine is the library's
`src/` code.

That engine (`src/Otto.{h,cpp}`, `src/Oscillator.{h,cpp}`) is a **modified
copy of OttoDIYLib 13.0.0**, not the stock library, and this walk depends on
the changes. Three upstream motion bugs are fixed here: slow moves truncated
to zero and then snapped (every `home()` was a snap), gait cycles finished
about 1% short and cut off mid-swing, and every walk and turn opened with a
whole-body jolt. It also adds what the calibration saves: per-servo
direction flips (`setInvert`), runtime gait tuning (`setGait`,
`setTurnBias`) and a variable-duration `home()`. The complete list of
divergences is [OTTO_LIB_CHANGES.md](../../OTTO_LIB_CHANGES.md).

**Do not also install `OttoDIYLib` from Library Manager.** Both provide an
`Otto.h`, and if the IDE resolves the include to upstream, everything still
compiles — and Otto walks with the old jerky gait, with no error anywhere.

## Run it

1. Calibrate first: [`OttoLegsCalibrate`](../OttoLegsCalibrate/), once.
2. **File → Examples → OttoFinder → OttoWalk**, Upload.
3. Stand him somewhere with room. He squares up, waits two seconds, then
   loops the routine. Serial Monitor (115200) narrates each move.

## If the walk is wrong

| Symptom | Usual cause |
|---|---|
| stands crooked, walks in a curve | no calibration on this board — run `OttoLegsCalibrate` |
| feet drag in arcs, "forward" barely moves | gait too timid for a heavy build — raise foot roll and lift in `OttoLegsCalibrate` |
| both feet rock (heel/toe) instead of leaning | one ankle servo runs mirrored — the flips in `OttoLegsCalibrate` fix it |
| board resets mid-step | power — see the note above |
| one joint never moves | wiring order — check each servo is on the pad the table says |

## Quirks worth knowing

- **Calibration lives on the chip**, not in the sketch — re-flashing keeps
  it, but a different board starts from zero and each robot must be
  calibrated on its own chip.
- **Timers:** the sketch claims LEDC timers 1–3 and leaves 0 for the camera,
  like every servo sketch in this repo. Keep the habit.
- The walk is servo waves and timing, not steps — a paragraph in the
  sketch's header explains it, and it's why calibration matters as much as
  it does.
