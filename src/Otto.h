//----------------------------------------------------------------
//-- Otto - four-servo biped motion
//--
//-- Derived from OttoDIYLib 13.0.0 (GPL-3.0), https://github.com/OttoDIY
//-- Trimmed and reworked for this project. Every divergence from upstream is
//-- listed in OTTO_LIB_CHANGES.md - read that before pulling in a newer
//-- upstream release, because the gait rework is not a cosmetic diff.
//--
//-- WHY THIS IS VENDORED RATHER THAN AN INSTALLED LIBRARY. The gait code below
//-- is substantially rewritten and the registry copy would silently put the old
//-- motion back. Do not also install OttoDIYLib from Library Manager: both ship
//-- an Otto.h, and the IDE would resolve <Otto.h> to whichever it found first.
//--
//-- Otto is four servos and nothing else. Two hips ("legs") that yaw about the
//-- vertical axis, and two ankles ("feet") that roll about a horizontal one.
//-- Walking is those four driven as sine oscillators at fixed phase offsets:
//-- the ankles roll together to lean the body onto one foot, and the hips swing
//-- a quarter cycle later to swing the unweighted one forward.
//----------------------------------------------------------------
#ifndef Otto_h
#define Otto_h

#include <ESP32Servo.h>

#include "Oscillator.h"

//-- Direction arguments for walk() and turn().
#define FORWARD   1
#define BACKWARD -1
#define LEFT      1
#define RIGHT    -1

//-- Index of each servo in the internal arrays, and the order every
//-- four-argument call below uses. Upstream calls these YL/YR/RL/RR - Y for
//-- yaw (the hips) and R for roll (the ankles).
enum ServoIndex {
  SERVO_LEFT_LEG = 0,   //-- left hip, yaw
  SERVO_RIGHT_LEG = 1,  //-- right hip, yaw
  SERVO_LEFT_FOOT = 2,  //-- left ankle, roll
  SERVO_RIGHT_FOOT = 3,
  SERVO_COUNT = 4
};

class Otto {
 public:
  //-- Attaches the four servos. Call ESP32PWM::allocateTimer(1..3) BEFORE
  //-- this on a board whose camera holds LEDC timer 0 - see setupLegs() in
  //-- finder.cpp for why that is not optional.
  void init(int leftLegPin, int rightLegPin, int leftFootPin, int rightFootPin);

  void attachServos();
  //-- Go limp. Four loaded servos draw current even standing still, so the
  //-- product detaches whenever it is not about to move.
  void detachServos();

  //-- Per-servo zero offset in degrees, correcting for how the horns happened
  //-- to seat on the splines. Positive lifts the joint. Persisted by the
  //-- caller - this project keeps them in NVS, not EEPROM.
  void setTrims(int leftLeg, int rightLeg, int leftFoot, int rightFoot);

  //-- Per-servo direction flip, for joints assembled the opposite hand to a
  //-- stock Otto. The walk leans onto one foot by rolling both ankles the same
  //-- way in the world; if one ankle servo is mirrored, the same command rocks
  //-- the feet in opposite directions instead and Otto never unweights a foot.
  //-- Flip that one servo and every gait works unchanged.
  void setInvert(bool leftLeg, bool rightLeg, bool leftFoot, bool rightFoot);

  //-- Gait tunables, used by walk() and turn(). The stock values suit a bare
  //-- Otto; one carrying a camera, an LCD and a speaker shifts its weight
  //-- differently, so these are settable at runtime and tuned against a real
  //-- floor - see legs_test.cpp.
  //--   hipSwingDeg  hip yaw amplitude
  //--   footRollDeg  ankle roll amplitude - what unweights the swinging foot
  //--   footLiftDeg  ankle roll offset, i.e. how much he tiptoes
  //--   turnBiasDeg  the *weak* side's hip amplitude while turning. Smaller
  //--                turns sharper; 0 pivots on the spot.
  void setGait(int hipSwingDeg, int footRollDeg, int footLiftDeg, int turnBiasDeg);

  //-- Separate turn bias per direction, for a body that turns one way better
  //-- than the other. setGait() sets both sides to its single turnBiasDeg.
  void setTurnBias(int leftBiasDeg, int rightBiasDeg);

  //-- Move all four servos to `targets` (degrees, 0-180, 90 = centre) over
  //-- `durationMs`, interpolating so the move is smooth rather than a snap.
  void moveServos(int durationMs, const int targets[SERVO_COUNT]);
  //-- One servo straight to one angle, no interpolation. For bring-up tests.
  void moveSingleServo(int servoIndex, int degrees);

  //-- All four servos square at 90, then detach. This is the pose every gait
  //-- starts and ends from, so a frame captured after a move is taken from a
  //-- known stance. Does nothing if Otto is already resting.
  void home(int durationMs = 500);
  bool isResting();

  //-- Gaits. `steps` is how many oscillation cycles to run and takes a
  //-- fraction; `periodMs` is one cycle, where higher is slower - 500 is brisk,
  //-- 1000 normal, 2000 laboured. `heightDeg` scales how big the dance moves are.
  void walk(float steps = 4, int periodMs = 1000, int dir = FORWARD);
  void turn(float steps = 4, int periodMs = 2000, int dir = LEFT);
  void jump(float steps = 1, int periodMs = 2000);
  void bend(int steps = 1, int periodMs = 1400, int dir = LEFT);
  void shakeLeg(int steps = 1, int periodMs = 2000, int dir = RIGHT);

  //-- Dance moves. Same four servos, nothing airborne.
  void updown(float steps = 1, int periodMs = 1000, int heightDeg = 20);
  void swing(float steps = 1, int periodMs = 1000, int heightDeg = 20);
  void tiptoeSwing(float steps = 1, int periodMs = 900, int heightDeg = 20);
  void jitter(float steps = 1, int periodMs = 500, int heightDeg = 20);
  void ascendingTurn(float steps = 1, int periodMs = 900, int heightDeg = 20);
  void moonwalker(float steps = 1, int periodMs = 900, int heightDeg = 20, int dir = LEFT);
  void crusaito(float steps = 1, int periodMs = 900, int heightDeg = 20, int dir = FORWARD);
  void flapping(float steps = 1, int periodMs = 1000, int heightDeg = 20, int dir = FORWARD);

 private:
  //-- Run one gait. Eases into the starting pose, then oscillates all four
  //-- servos for `steps` cycles. Every gait above is a call to this with a
  //-- different set of amplitudes, offsets and phase offsets.
  //--   amplitudeDeg  peak swing either side of the offset, per servo
  //--   offsetDeg     centre the sine swings about, per servo
  //--   phaseOffset   where in the cycle each servo starts, radians
  void runGait(const int amplitudeDeg[SERVO_COUNT], const int offsetDeg[SERVO_COUNT],
               int periodMs, const double phaseOffset[SERVO_COUNT], float steps);

  //-- The oscillation itself, phase driven from the wall clock.
  void oscillateServos(const int amplitudeDeg[SERVO_COUNT], const int offsetDeg[SERVO_COUNT],
                       int periodMs, const double phaseOffset[SERVO_COUNT], float cycles);

  Oscillator servo[SERVO_COUNT];
  int servoPins[SERVO_COUNT];

  //-- True once home() has squared and detached the servos. Tracked so a gait
  //-- knows to re-attach, and so a redundant home() costs nothing.
  bool resting = false;

  //-- Gait tunables. Stock Otto values unless setGait() says otherwise.
  int gaitHipSwing = 30;
  int gaitFootRoll = 20;
  int gaitFootLift = 4;
  int gaitTurnBiasLeft = 10;
  int gaitTurnBiasRight = 10;
};

#endif
