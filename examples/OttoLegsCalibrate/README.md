# OttoLegsCalibrate — set up the legs, once per robot

An interactive workbench driven from the Serial Monitor: sweep each servo on
its own, set the per-servo trims until Otto stands square, tune the walk,
and flip any servo that runs mirrored. **Everything saves to the board as
you go** — `OttoWalk` and `OttoFinder` load it at boot.

New to the board or the IDE? Do [TUTORIAL.md](../../TUTORIAL.md) first.
Wiring is the same as [`OttoWalk`](../OttoWalk/README.md) — four SG90s on
D0–D3, with the same power note.

## Why this exists

A servo horn only fits its shaft in coarse steps, so every assembled joint
sits a few degrees off square — different on every robot. The trims cancel
that, a correction in degrees per servo. They live in the board's flash:
they survive re-flashing, but they do **not** travel to another board.

Calibrate once per robot, and again after rebuilding a leg or swapping a
servo.

## The procedure

Upload, open the Serial Monitor at 115200, and the full key menu prints.
The order that works:

1. **Prove all four move** — press `1` `2` `3` `4`; each servo sweeps in
   turn. A dead one here is wiring, not calibration.
2. **Trim the legs standing** — `a`/`z` (left) and `k`/`m` (right) until he
   stands square. The body is free to tilt, so you see every nudge.
3. **Trim the feet OFF the floor** — hold him up, then `s`/`x` and `n`/`,`
   until both feet are flat. A foot with weight on it can't rotate: the
   servo stalls and the keys look dead, which is how people end up with
   huge wrong trims. (Any trim past about 10 is that mistake — press `c`
   and redo the pair.)
4. **Check the lean** — `w` sways the ankles. He should lean side to side
   with both feet flat on the floor. Feet rocking heel/toe on the spot
   means an ankle runs mirrored — flip it with `#` or `$` and try `w`
   again. The menu covers the other mirror cases (`f` walking backward,
   hips scissoring).
5. **Tune the walk** — `f` to walk, then the gait keys (`e/d`, `t/g`,
   `y/u`, `i/o`, `7/8`) until steps look confident. Heavy, front-loaded
   builds need more foot roll and lift than stock Otto — symptoms of too
   little are feet dragging in arcs and turns that twist without rotating.

Every change saves instantly; there is no "save" key to forget.

## Quirks worth knowing

- **Trims are per-robot, per-chip.** Stored in flash ("NVS"), not in the
  sketch — a fresh board reads all zeroes.
- **`0` detaches all servos** (they go limp and cool). Handy to check
  whether a brownout elsewhere is the legs' fault.
- **A big trim eats travel:** the servo is sent angle + trim, and anything
  past 180° gets clamped. Another sign a foot was trimmed while stalled.
- **Timers 1–3, not 0** — same camera-clock rule as every servo sketch
  here; the call stays so this file matches `OttoFinder`.
- **The flips and gait keys need this repo's Otto library.** `setInvert()`
  and `setGait()` are additions in the modified `src/Otto.{h,cpp}`, not in
  stock OttoDIYLib — see
  [OTTO_LIB_CHANGES.md](../../OTTO_LIB_CHANGES.md).
