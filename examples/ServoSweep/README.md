# ServoSweep — setting up one servo

Sweeps a single SG90 servo slowly side to side. The simplest possible check
that a servo, its wiring and the board all work.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first — it
covers installing everything and the board settings. This file is just the
component.

## What you need

- XIAO ESP32S3 (the Sense expansion board can stay on; it isn't used)
- one **SG90** micro servo (MG90S works the same)
- three jumper wires

## Wiring

| Servo wire | Goes to | |
|---|---|---|
| orange | pad **D0** | the control signal |
| red | pad **5V** | power |
| brown | pad **GND** | ground |

The 5V pad is the corner pin next to GND on the underside edge — check the
pinout printed on the board or Seeed's pinout diagram, not the pad order in
your head. Swapping red and brown will not destroy an SG90 instantly, but
don't test that.

One servo on USB power is fine. Four servos moving at once can dip the USB
supply enough to reset things — a full Otto wants a separate servo supply
with a shared ground.

## Library

`ESP32Servo` by Kevin Harrington, **version 3.0.9 exactly**. In Library
Manager, pick the version from the dropdown before clicking Install, and
decline any later offer to update. Newer versions (3.1.x+) wire some servos'
pins to copies of *other* servos' signals, while their own commands go
nowhere — servos mirror each other and ignore you, which looks exactly like a
mechanical fault and is nearly impossible to diagnose from the outside. See
[OTTO_LIB_CHANGES.md](../../OTTO_LIB_CHANGES.md).

## Run it

1. **File → Examples → OttoFinder → ServoSweep**, Upload.
2. **Tools → Serial Monitor**, 115200 baud.
3. The horn centres, pauses a second, then sweeps 60°–120° back and forth
   forever. The monitor prints a line per sweep.

## If it doesn't move

| Symptom | Usual cause |
|---|---|
| silent and limp | no power — check red/brown on 5V/GND, and that you're on USB (the 5V pad is dead on battery) |
| holds stiff at one angle, never moves | powered but no signal — orange wire not on D0, or on a different pad than `SERVO_PIN` says |
| twitches/judders, resets | power sag — too many servos on USB, or a bad jumper |
| moves the wrong amount | it's a 360° "continuous rotation" servo, not an SG90 — those interpret angles as speed |

## Quirks worth knowing

- **Pads vs GPIOs:** the board prints D0 on the pad, but code needs the
  chip's number — D0 is GPIO 1, which is why the sketch says `SERVO_PIN 1`.
- **Timers:** the sketch claims LEDC timers 1–3 and leaves timer 0 alone,
  because the camera generates its clock on timer 0. Pointless in this
  sketch, essential the day servos and camera share a board — keep the habit.
- Otto's other three servos are on D1 (GPIO 2), D2 (GPIO 3) and D3 (GPIO 4) —
  change `SERVO_PIN` to test each in turn.
