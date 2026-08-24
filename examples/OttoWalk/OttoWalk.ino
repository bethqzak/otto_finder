//-- Updated: 2026-08-24 01:06
//----------------------------------------------------------------
//-- Otto walks - the simplest thing that uses all four legs
//--
//-- A short walking routine on repeat: forward, turn one way, turn the
//-- other, back, little jump, rest. It uses the Otto library (this repo's
//-- src/ folder) the same way the full OttoFinder does - this example is
//-- the walking code with everything else stripped away.
//--
//-- RUN OttoLegsCalibrate FIRST. Every servo is fitted to its horn slightly
//-- off-square, so each robot needs per-servo corrections ("trims") worked
//-- out once and saved on the board. This sketch loads whatever was saved;
//-- on an uncalibrated board everything still runs, but Otto will stand
//-- crooked and walk in a curve.
//--
//-- WIRING - four SG90 servos:
//--   right leg (hip)    -> pad D0     right foot (ankle) -> pad D1
//--   left  foot (ankle) -> pad D2     left  leg (hip)    -> pad D3
//--   all red wires -> 5V, all brown wires -> GND
//-- Four servos walking is more than USB alone can reliably feed - if the
//-- board resets mid-step, give the servos their own 5V supply and connect
//-- its ground to the board's GND.
//--
//-- WHAT YOU SHOULD SEE
//-- Otto stands square, waits a moment, then loops the routine. Stand him
//-- on a table with room to wander, or hold him just off the bench first
//-- to check all four joints move. Serial Monitor at 115200 narrates.
//--
//-- HOW OTTO WALKS (one paragraph)
//-- No joint "steps". Each servo just swings back and forth on a smooth
//-- wave, and walking comes from the timing between them: the ankles roll
//-- to lean the body onto one foot, which unweights the other, and the hips
//-- swing the free leg forward - repeat, mirrored. That's why calibration
//-- matters so much: the pattern assumes every joint's centre really is
//-- centred.
//----------------------------------------------------------------
#include <Arduino.h>
#include <ESP32Servo.h>
#include <Otto.h>         // the walking engine, from this library's src/
#include <Preferences.h>  // reads the saved calibration out of flash

// The pads printed on the board (D0...) are not the chip's GPIO numbers,
// and the GPIO numbers are what the code needs.
#define LEG_RIGHT_LEG 1   // pad D0
#define LEG_RIGHT_FOOT 2  // pad D1
#define LEG_LEFT_FOOT 3   // pad D2
#define LEG_LEFT_LEG 4    // pad D3

// How long one full stride takes, in milliseconds. Smaller = faster walking,
// but push it too low and the servos can't keep up with the wave.
#define STEP_TIME 1000

Otto bot;  // the robot object - our handle for all four servos at once

// setup() runs ONCE when the board powers on or resets.
void setup() {
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== Otto walks - a routine on repeat ===");

  // The camera makes its clock with internal timer 0, and the servo library
  // grabs timers starting at 0 unless told otherwise. No camera in this
  // sketch, but the habit prevents a very confusing bug when there is one.
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);

  // Tell Otto which servo is on which pin. Order matters: left leg, right
  // leg, left foot, right foot.
  bot.init(LEG_LEFT_LEG, LEG_RIGHT_LEG, LEG_LEFT_FOOT, LEG_RIGHT_FOOT);

  // Load the calibration OttoLegsCalibrate saved into flash memory. The
  // second value in each get is the default used if nothing was ever saved.
  Preferences prefs;
  prefs.begin("otto-cal", true);  // true = read-only
  int trimLL = prefs.getInt("YL", 0);  // per-servo centre corrections, degrees
  int trimRL = prefs.getInt("YR", 0);
  int trimLF = prefs.getInt("RL", 0);
  int trimRF = prefs.getInt("RR", 0);
  int hipSwing = prefs.getInt("GH", 30);   // how far the hips swing
  int footRoll = prefs.getInt("GF", 20);   // how far the ankles roll (the lean)
  int footLift = prefs.getInt("GL", 4);    // extra lift for the swinging foot
  int turnBias = prefs.getInt("GW", 10);   // how asymmetric a turn is
  int flips = prefs.getInt("INV", 0);      // which servos run mirrored
  prefs.end();

  bot.setTrims(trimLL, trimRL, trimLF, trimRF);
  bot.setGait(hipSwing, footRoll, footLift, turnBias);
  bot.setInvert(flips & 1, flips & 2, flips & 4, flips & 8);

  if (trimLL == 0 && trimRL == 0 && trimLF == 0 && trimRF == 0)
    Serial.println("no saved trims - run OttoLegsCalibrate, or expect a crooked walk");
  else
    Serial.printf("loaded trims %d/%d/%d/%d\n", trimLL, trimRL, trimLF, trimRF);

  bot.home();  // stand square and still
  Serial.println("standing - routine starts in 2s");
  delay(2000);
}

// loop() runs the routine over and over, forever. Each move takes a number
// of steps (or seconds) and a speed, then home() squares him up again.
void loop() {
  Serial.println("forward x3");
  bot.walk(3, STEP_TIME, FORWARD);  // 3 strides
  bot.home();
  delay(500);

  Serial.println("turn left, turn right");
  bot.turn(2, STEP_TIME, LEFT);
  bot.turn(2, STEP_TIME, RIGHT);
  bot.home();
  delay(500);

  Serial.println("backward x3");
  bot.walk(3, STEP_TIME, BACKWARD);
  bot.home();
  delay(500);

  Serial.println("jump!");
  bot.jump(1, 500);
  bot.home();

  Serial.println("resting 3s\n");
  delay(3000);
}

//-- TRY CHANGING
//--   STEP_TIME        -> 700 hurries him, 1500 is a careful shuffle
//--   the step counts  -> walk(10, ...) crosses a desk. Mind the edge
//--   the routine      -> bot.swing(4, 1000, 20) sways side to side;
//--                       reorder the moves and make him dance
//--   detach at rest   -> bot.detachServos() lets the motors go limp and
//--                       cool between routines (they re-attach on the next
//--                       move)
