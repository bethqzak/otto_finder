//----------------------------------------------------------------
//-- Otto - four-servo biped motion. See Otto.h for the API and
//-- OTTO_LIB_CHANGES.md for every divergence from upstream OttoDIYLib 13.0.0.
//--
//-- Derived from OttoDIYLib (GPL-3.0), https://github.com/OttoDIY
//-- Original oscillator concept: Juan Gonzalez-Gomez (Obijuan).
//----------------------------------------------------------------
#include "Otto.h"

#include <Arduino.h>

//-- One servo frame at 50Hz. Every gait writes on this beat.
static const int SERVO_FRAME_MS = 20;

//-- How long to ease into a gait's opening pose. See runGait().
static const int GAIT_ENTRY_MS = 150;

void Otto::init(int leftLegPin, int rightLegPin, int leftFootPin, int rightFootPin) {
  servoPins[SERVO_LEFT_LEG] = leftLegPin;
  servoPins[SERVO_RIGHT_LEG] = rightLegPin;
  servoPins[SERVO_LEFT_FOOT] = leftFootPin;
  servoPins[SERVO_RIGHT_FOOT] = rightFootPin;

  attachServos();
  resting = false;
}

///////////////////////////////////////////////////////////////////
//-- ATTACH, DETACH AND CALIBRATION -----------------------------//
///////////////////////////////////////////////////////////////////

void Otto::attachServos() {
  for (int i = 0; i < SERVO_COUNT; i++) servo[i].attach(servoPins[i]);
}

void Otto::detachServos() {
  for (int i = 0; i < SERVO_COUNT; i++) servo[i].detach();
}

void Otto::setTrims(int leftLeg, int rightLeg, int leftFoot, int rightFoot) {
  servo[SERVO_LEFT_LEG].setTrim(leftLeg);
  servo[SERVO_RIGHT_LEG].setTrim(rightLeg);
  servo[SERVO_LEFT_FOOT].setTrim(leftFoot);
  servo[SERVO_RIGHT_FOOT].setTrim(rightFoot);
}

void Otto::setInvert(bool leftLeg, bool rightLeg, bool leftFoot, bool rightFoot) {
  servo[SERVO_LEFT_LEG].setReversed(leftLeg);
  servo[SERVO_RIGHT_LEG].setReversed(rightLeg);
  servo[SERVO_LEFT_FOOT].setReversed(leftFoot);
  servo[SERVO_RIGHT_FOOT].setReversed(rightFoot);
}

void Otto::setGait(int hipSwingDeg, int footRollDeg, int footLiftDeg, int turnBiasDeg) {
  gaitHipSwing = hipSwingDeg;
  gaitFootRoll = footRollDeg;
  gaitFootLift = footLiftDeg;
  gaitTurnBiasLeft = gaitTurnBiasRight = turnBiasDeg;
}

void Otto::setTurnBias(int leftBiasDeg, int rightBiasDeg) {
  gaitTurnBiasLeft = leftBiasDeg;
  gaitTurnBiasRight = rightBiasDeg;
}

///////////////////////////////////////////////////////////////////
//-- BASIC MOTION -----------------------------------------------//
///////////////////////////////////////////////////////////////////

void Otto::moveServos(int durationMs, const int targets[SERVO_COUNT]) {
  attachServos();
  resting = false;

  //-- Already there? Then there is nothing to smooth and no reason to wait.
  bool atTarget = true;
  for (int i = 0; i < SERVO_COUNT; i++) {
    if (targets[i] != servo[i].position()) {
      atTarget = false;
      break;
    }
  }
  if (atTarget) return;

  if (durationMs > SERVO_FRAME_MS) {
    //-- Interpolate in float from the starting pose, computing each frame's
    //-- position from elapsed time rather than accumulating an increment.
    //--
    //-- Upstream added a float increment to the servo's *int* position every
    //-- 10ms, so any move slower than a degree per tick truncated to nothing:
    //-- the servos sat still for the whole "smooth" move, then a catch-up loop
    //-- slammed all four to the target in one frame. A 500ms home() from a gait
    //-- pose is exactly such a move - ~30 degrees over 50 ticks is 0.6 deg/tick,
    //-- truncated to zero - so every home() was a snap.
    float start[SERVO_COUNT];
    for (int i = 0; i < SERVO_COUNT; i++) start[i] = servo[i].position();

    unsigned long began = millis();
    for (unsigned long elapsed = 0; elapsed < (unsigned long)durationMs;
         elapsed = millis() - began) {
      float progress = (float)elapsed / durationMs;
      for (int i = 0; i < SERVO_COUNT; i++)
        servo[i].setPosition(round(start[i] + (targets[i] - start[i]) * progress));
      delay(10);
    }
  }

  //-- Land exactly on the target rather than wherever the last frame fell.
  for (int i = 0; i < SERVO_COUNT; i++) servo[i].setPosition(targets[i]);
}

void Otto::moveSingleServo(int servoIndex, int degrees) {
  if (servoIndex < 0 || servoIndex >= SERVO_COUNT) return;
  if (degrees < 0 || degrees > 180) degrees = 90;

  attachServos();
  resting = false;
  servo[servoIndex].setPosition(degrees);
}

void Otto::oscillateServos(const int amplitudeDeg[SERVO_COUNT],
                           const int offsetDeg[SERVO_COUNT], int periodMs,
                           const double phaseOffset[SERVO_COUNT], float cycles) {
  for (int i = 0; i < SERVO_COUNT; i++) {
    servo[i].setOffset(offsetDeg[i]);
    servo[i].setAmplitude(amplitudeDeg[i]);
    servo[i].setPhaseOffset(phaseOffset[i]);
  }

  //-- Derive the phase from the wall clock, one write per servo frame.
  //--
  //-- Upstream ran a per-sample accumulator that advanced 2*pi/33 every >30ms.
  //-- That stepped coarsely against the servo's 50Hz frame, and integer
  //-- division left a nominal 1000ms period finishing about 1% short of a full
  //-- turn - so every gait was cut off mid-swing and home() then yanked the
  //-- servos in from a different pose each time.
  unsigned long began = millis();
  unsigned long durationMs = (unsigned long)((double)periodMs * cycles);
  for (unsigned long elapsed = 0; elapsed < durationMs; elapsed = millis() - began) {
    double phase = 2 * M_PI * (double)elapsed / (double)periodMs;
    for (int i = 0; i < SERVO_COUNT; i++) servo[i].writeAtPhase(phase);
    delay(SERVO_FRAME_MS);
  }

  //-- Land exactly on the end of the requested cycle, so whole cycles chain
  //-- without a seam and home() always starts from the same known pose.
  double endPhase = 2 * M_PI * (double)durationMs / (double)periodMs;
  for (int i = 0; i < SERVO_COUNT; i++) servo[i].writeAtPhase(endPhase);
}

void Otto::runGait(const int amplitudeDeg[SERVO_COUNT], const int offsetDeg[SERVO_COUNT],
                   int periodMs, const double phaseOffset[SERVO_COUNT], float steps) {
  attachServos();
  resting = false;

  //-- Ease into the gait's opening pose first. The sine starts each foot at its
  //-- phase offset - 16 to 24 degrees off centre - and upstream commanded that
  //-- in a single servo frame, which was a whole-body jolt at the start of
  //-- every walk and turn. Free when identical gaits chain, because moveServos()
  //-- returns immediately if the servos are already there.
  int entry[SERVO_COUNT];
  for (int i = 0; i < SERVO_COUNT; i++)
    entry[i] = round(amplitudeDeg[i] * sin(phaseOffset[i]) + offsetDeg[i]) + 90;
  moveServos(GAIT_ENTRY_MS, entry);

  //-- One continuous run; the phase carries through every cycle.
  oscillateServos(amplitudeDeg, offsetDeg, periodMs, phaseOffset, steps);
}

///////////////////////////////////////////////////////////////////
//-- HOME = Otto at rest ----------------------------------------//
///////////////////////////////////////////////////////////////////

void Otto::home(int durationMs) {
  if (resting) return;

  const int square[SERVO_COUNT] = {90, 90, 90, 90};
  moveServos(durationMs, square);

  detachServos();
  resting = true;
}

bool Otto::isResting() { return resting; }

///////////////////////////////////////////////////////////////////
//-- GAITS ------------------------------------------------------//
///////////////////////////////////////////////////////////////////

//-- Walking, forward or backward.
//--
//-- The hips are in phase with each other and the ankles are in phase with each
//-- other, but the two pairs sit a quarter cycle apart. The ankles roll first,
//-- leaning Otto onto one foot; a quarter cycle later the hips swing, carrying
//-- the now-unweighted foot forward. Flipping that quarter cycle to +90 walks
//-- him backward. The ankle offsets are equal and opposite so he tiptoes
//-- slightly, which stops the trailing foot scuffing.
void Otto::walk(float steps, int periodMs, int dir) {
  const int amplitude[SERVO_COUNT] = {gaitHipSwing, gaitHipSwing, gaitFootRoll, gaitFootRoll};
  const int offset[SERVO_COUNT] = {0, 0, gaitFootLift, -gaitFootLift};
  const double phaseOffset[SERVO_COUNT] = {0, 0, DEG2RAD(dir * -90), DEG2RAD(dir * -90)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Turning on the spot, the same coordination as walk() but with the two hips
//-- at different amplitudes. The leg that swings further takes bigger steps, so
//-- Otto describes an arc towards the other side. gaitTurnBias* is the weak
//-- side's amplitude: smaller means a sharper turn, and 0 pivots.
void Otto::turn(float steps, int periodMs, int dir) {
  int amplitude[SERVO_COUNT] = {gaitHipSwing, gaitHipSwing, gaitFootRoll, gaitFootRoll};
  const int offset[SERVO_COUNT] = {0, 0, gaitFootLift, -gaitFootLift};
  const double phaseOffset[SERVO_COUNT] = {0, 0, DEG2RAD(-90), DEG2RAD(-90)};

  //-- Big swing on the same-side hip, weak swing on the other. This is the
  //-- stock assignment and it is correct for this chassis: a 2 Aug build that
  //-- flipped it was calibrated while the server still mirrored the camera
  //-- frames, and once the mirroring was fixed that build observably turned
  //-- left when told RIGHT.
  if (dir == LEFT) {
    amplitude[SERVO_LEFT_LEG] = gaitHipSwing;
    amplitude[SERVO_RIGHT_LEG] = gaitTurnBiasLeft;
  } else {
    amplitude[SERVO_LEFT_LEG] = gaitTurnBiasRight;
    amplitude[SERVO_RIGHT_LEG] = gaitHipSwing;
  }

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Both ankles roll hard the same way, then back. Otto rises onto his toes; he
//-- does not actually leave the ground.
void Otto::jump(float steps, int periodMs) {
  (void)steps;
  const int up[SERVO_COUNT] = {90, 90, 150, 30};
  const int down[SERVO_COUNT] = {90, 90, 90, 90};
  moveServos(periodMs, up);
  moveServos(periodMs, down);
}

//-- Lean the whole body sideways over one foot and hold it, then straighten.
//-- Posed rather than oscillated, so the timings are fixed to avoid a topple.
void Otto::bend(int steps, int periodMs, int dir) {
  int lean[SERVO_COUNT] = {90, 90, 62, 35};
  int hold[SERVO_COUNT] = {90, 90, 62, 105};
  const int square[SERVO_COUNT] = {90, 90, 90, 90};

  if (dir == RIGHT) {
    lean[SERVO_LEFT_FOOT] = 180 - 35;
    lean[SERVO_RIGHT_FOOT] = 180 - 60;  //-- not 65; Otto is unbalanced
    hold[SERVO_LEFT_FOOT] = 180 - 105;
    hold[SERVO_RIGHT_FOOT] = 180 - 60;
  }

  const int bendMs = 800;  //-- fixed, to avoid falls
  for (int i = 0; i < steps; i++) {
    moveServos(bendMs / 2, lean);
    moveServos(bendMs / 2, hold);
    delay(periodMs * 0.8);
    moveServos(500, square);
  }
}

//-- Stand on one foot and waggle the other.
void Otto::shakeLeg(int steps, int periodMs, int dir) {
  const int waggles = 2;

  int plant[SERVO_COUNT] = {90, 90, 58, 35};
  int lift[SERVO_COUNT] = {90, 90, 58, 120};
  int shake[SERVO_COUNT] = {90, 90, 58, 60};
  const int square[SERVO_COUNT] = {90, 90, 90, 90};

  if (dir == LEFT) {
    plant[SERVO_LEFT_FOOT] = 180 - 35;
    plant[SERVO_RIGHT_FOOT] = 180 - 58;
    lift[SERVO_LEFT_FOOT] = 180 - 120;
    lift[SERVO_RIGHT_FOOT] = 180 - 58;
    shake[SERVO_LEFT_FOOT] = 180 - 60;
    shake[SERVO_RIGHT_FOOT] = 180 - 58;
  }

  const int plantMs = 1000;  //-- fixed, to avoid falls
  int shakeMs = max(periodMs - plantMs, 200 * waggles);

  for (int i = 0; i < steps; i++) {
    moveServos(plantMs / 2, plant);
    moveServos(plantMs / 2, lift);
    for (int j = 0; j < waggles; j++) {
      moveServos(shakeMs / (2 * waggles), shake);
      moveServos(shakeMs / (2 * waggles), lift);
    }
    moveServos(500, square);
  }

  delay(shakeMs);
}

///////////////////////////////////////////////////////////////////
//-- DANCE MOVES ------------------------------------------------//
//-- All of these are runGait() with different numbers. The hips are
//-- idle unless the amplitude array says otherwise.
///////////////////////////////////////////////////////////////////

//-- Bob up and down: the ankles half a cycle apart, so one rolls in as the
//-- other rolls out and the body rises and falls on the pair.
void Otto::updown(float steps, int periodMs, int heightDeg) {
  const int amplitude[SERVO_COUNT] = {0, 0, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg, -heightDeg};
  const double phaseOffset[SERVO_COUNT] = {0, 0, DEG2RAD(-90), DEG2RAD(90)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Sway side to side with both feet flat. The ankles are in phase and the
//-- offset is half the amplitude, so the lean never lifts a heel.
//--
//-- This is the cleanest test of ankle direction: leaning is correct, feet
//-- rocking onto heel and toe while the body stays put means one ankle servo is
//-- mirrored. See setInvert().
void Otto::swing(float steps, int periodMs, int heightDeg) {
  const int amplitude[SERVO_COUNT] = {0, 0, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg / 2, -heightDeg / 2};
  const double phaseOffset[SERVO_COUNT] = {0, 0, 0, 0};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- swing() with a full-amplitude offset instead of half, so the heels stay off
//-- the floor throughout.
void Otto::tiptoeSwing(float steps, int periodMs, int heightDeg) {
  const int amplitude[SERVO_COUNT] = {0, 0, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg, -heightDeg};
  const double phaseOffset[SERVO_COUNT] = {0, 0, 0, 0};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Twist: the hips half a cycle apart with the ankles idle. Clamped, because a
//-- big amplitude walks the feet into each other.
void Otto::jitter(float steps, int periodMs, int heightDeg) {
  heightDeg = min(25, heightDeg);
  const int amplitude[SERVO_COUNT] = {heightDeg, heightDeg, 0, 0};
  const int offset[SERVO_COUNT] = {0, 0, 0, 0};
  const double phaseOffset[SERVO_COUNT] = {DEG2RAD(-90), DEG2RAD(90), 0, 0};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- jitter() while bobbing: all four servos moving, hips and ankles each half a
//-- cycle apart. Clamped harder still, since the ankles are busy too.
void Otto::ascendingTurn(float steps, int periodMs, int heightDeg) {
  heightDeg = min(13, heightDeg);
  const int amplitude[SERVO_COUNT] = {heightDeg, heightDeg, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg + 4, -heightDeg + 4};
  const double phaseOffset[SERVO_COUNT] = {DEG2RAD(-90), DEG2RAD(90), DEG2RAD(-90),
                                           DEG2RAD(90)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- A travelling wave across the two ankles, like a two-segment worm. Two servos
//-- 120 degrees out of phase crawl; Otto's ankles are mirrored, so the phase
//-- difference actually handed to the oscillators is 180 - 120 = 60 degrees.
void Otto::moonwalker(float steps, int periodMs, int heightDeg, int dir) {
  const int amplitude[SERVO_COUNT] = {0, 0, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg / 2 + 2, -heightDeg / 2 - 2};
  const int lead = -dir * 90;
  const double phaseOffset[SERVO_COUNT] = {0, 0, DEG2RAD(lead),
                                           DEG2RAD(-60 * dir + lead)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Halfway between moonwalker() and walk(): the wave across the ankles, but
//-- with the hips swinging too.
void Otto::crusaito(float steps, int periodMs, int heightDeg, int dir) {
  const int amplitude[SERVO_COUNT] = {25, 25, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg / 2 + 4, -heightDeg / 2 - 4};
  const double phaseOffset[SERVO_COUNT] = {90, 90, 0, DEG2RAD(-60 * dir)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}

//-- Hips and ankles both half a cycle apart, so he flaps forward or back on the
//-- spot without really travelling.
void Otto::flapping(float steps, int periodMs, int heightDeg, int dir) {
  const int amplitude[SERVO_COUNT] = {12, 12, heightDeg, heightDeg};
  const int offset[SERVO_COUNT] = {0, 0, heightDeg - 10, -heightDeg + 10};
  const double phaseOffset[SERVO_COUNT] = {0, DEG2RAD(180), DEG2RAD(-90 * dir),
                                           DEG2RAD(90 * dir)};

  runGait(amplitude, offset, periodMs, phaseOffset, steps);
}
