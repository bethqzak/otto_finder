//-- Updated: 2026-08-24 01:07
//----------------------------------------------------------------
//-- Otto legs calibrate - set up the legs, once per robot
//--
//-- An interactive workbench for the legs, driven from the Serial Monitor:
//-- move each servo on its own, set the per-servo corrections ("trims"),
//-- tune the walk, and flip any servo that runs mirrored. Everything you
//-- set is SAVED ON THE BOARD as you go - OttoWalk and OttoFinder load it
//-- at boot, so this is a do-once job per robot (redo it after rebuilding
//-- a leg or swapping a servo).
//--
//-- WHY CALIBRATION EXISTS
//-- A servo horn only fits the shaft in coarse steps, so every joint is
//-- assembled a few degrees off square. The trims cancel that: each is a
//-- correction in degrees added to everything that servo is asked to do.
//-- You nudge them until Otto stands square, and they're stored in the
//-- board's flash (they survive re-flashing, but do NOT travel to another
//-- board - each robot is calibrated on its own chip).
//--
//--   File > Examples > OttoFinder > OttoLegsCalibrate, Upload,
//--   then Tools > Serial Monitor at 115200 - the menu lists every key.
//--
//-- Wiring, as built:
//--   D0 (GPIO1) right leg     D1 (GPIO2) right foot
//--   D3 (GPIO4) left leg      D2 (GPIO3) left foot
//--
//-- HOW TO CALIBRATE, in order:
//--   1. press 1,2,3,4 - each servo sweeps in turn. All four must move.
//--   2. stand him up. Trim the LEGS (a/z and k/m) until he stands square.
//--   3. LIFT HIM OFF THE FLOOR and trim the FEET (s/x and n/,) until both
//--      are flat and level. A foot with weight on it can't move - trimming
//--      it on the ground just stalls the servo and the keys look dead.
//--   4. press w (sway). He should LEAN side to side with both feet flat.
//--      Feet rocking on the spot instead means an ankle runs mirrored -
//--      the menu explains which key flips which servo.
//--   5. press f (walk). Tune the gait keys until the steps look confident.
//--
//-- THE ONE THING THAT MATTERS for combining with the camera later: the
//-- camera makes its clock with LEDC timer 0, and the servo library helps
//-- itself to timers starting at 0 unless told otherwise. allocateTimer(1..3)
//-- below keeps the two out of each other's way. No camera in this sketch,
//-- but the call stays so this file matches what OttoFinder does.
//----------------------------------------------------------------
#include <Arduino.h>
#include <ESP32Servo.h>
#include <Otto.h>
#include <Preferences.h>

// D0..D3, right side first. Nothing else on the board wants these four.
#define LEG_RIGHT_LEG  1  // D0
#define LEG_RIGHT_FOOT 2  // D1
#define LEG_LEFT_FOOT  3  // D2
#define LEG_LEFT_LEG   4  // D3

Otto bot;
Preferences prefs;

// Per-servo zero offsets, in degrees. Positive lifts the joint.
int trimLeftLeg, trimRightLeg, trimLeftFoot, trimRightFoot;

// Gait tunables, same NVS namespace as the trims so they travel together.
// Stock Otto defaults - but this Otto carries a camera, an LCD and a speaker,
// and a nose-heavy robot drags its feet in arcs instead of stepping unless
// the roll is big enough to actually unweight the swinging foot. Symptoms of
// too little: backward walks forward, turns twist without rotating.
int hipSwing, footRoll, footLift, turnBias, gaitPeriodMs;

// Direction flips, one bit per servo in init() order: 1=left leg, 2=right
// leg, 4=left foot, 8=right foot. If the legs aren't a mirrored pair, one
// ankle turns the opposite way to a stock build - the stock in-phase walk
// then rocks both feet (one heel down, the other toes up) instead of
// leaning him onto one foot. Flipping that one servo restores the lean.
int directionFlips;

void loadTrims();
void saveTrims();
void printTrims();
void saveGait();
void printGait();
void applyInvert();
void saveInvert();
void printInvert();
void showMenu();
void handleKey(char c);
void standStill();
void sweepOne(int servoIndex, const char *name);
void sweepRange(int servoIndex, int trim, const char *name);

void setup() {
  Serial.begin(115200);
  uint32_t waited = millis();
  while (!Serial && millis() - waited < 3000) delay(50);
  delay(500);

  Serial.println("\n================================");
  Serial.println("  OTTO LEGS CALIBRATE");
  Serial.println("================================");

  // Before any servo attaches. Leaves LEDC timer 0 for the camera.
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);

  bot.init(LEG_LEFT_LEG, LEG_RIGHT_LEG, LEG_LEFT_FOOT, LEG_RIGHT_FOOT);
  Serial.printf("[INIT] left leg=D3/%d  right leg=D0/%d  left foot=D2/%d  "
                "right foot=D1/%d\n",
                LEG_LEFT_LEG, LEG_RIGHT_LEG, LEG_LEFT_FOOT, LEG_RIGHT_FOOT);

  loadTrims();
  bot.setTrims(trimLeftLeg, trimRightLeg, trimLeftFoot, trimRightFoot);
  bot.setGait(hipSwing, footRoll, footLift, turnBias);
  applyInvert();
  printTrims();
  printGait();
  printInvert();

  bot.home();
  Serial.println("[INIT] home - all four should be square and still");
  showMenu();
}

void loop() {
  if (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') return;
    handleKey(c);
  }
  delay(10);
}

void showMenu() {
  Serial.println("\n--- moves ---");
  Serial.println("  h  home        f  walk forward 2   b  walk back 2");
  Serial.println("  l  turn left   r  turn right       j  jump");
  Serial.println("  w  sway - ankles only, he should LEAN side to side");
  Serial.println("--- trims (saved as you go) ---");
  Serial.println("  a/z  left leg +/-     s/x  left foot +/-");
  Serial.println("  k/m  right leg +/-    n/,  right foot +/-");
  Serial.println("  p  print trims + gait 0  detach servos (go limp)");
  Serial.println("  c  zero all trims");
  Serial.println("--- gait (saved as you go; press f after each change) ---");
  Serial.println("  e/d  hip swing +/-2   t/g  foot roll +/-2");
  Serial.println("  y/u  foot lift +/-1   i/o  turn bias +/-2");
  Serial.println("  8/7  period +/-100ms  G  stock gait");
  Serial.println("Feet dragging, back walking forward, turns not rotating:");
  Serial.println("more foot roll (t), more lift (y), slower period (8).");
  Serial.println("Turns weak: less turn bias (o), down to 0 for a pivot.");
  Serial.println("--- servo direction (saved as you go; shift + servo number) ---");
  Serial.println("  !  left leg   @  right leg   #  left foot   $  right foot");
  Serial.println("Walking should lean him onto one foot, swing the hips, then");
  Serial.println("plant the hovering foot. If instead both feet stay down and");
  Serial.println("rock - one heel down, the other toes up - one ankle is");
  Serial.println("mirrored: flip a foot (# or $) and press w. Sway leaning him");
  Serial.println("side to side = fixed; feet rocking in place = flip the other");
  Serial.println("foot instead. If f then walks BACKWARD, both feet are wrong");
  Serial.println("together: flip both. Hips scissoring (toes pinching in/out");
  Serial.println("as he steps): flip a leg (! or @) the same way.");
  Serial.println("Flipping a servo also flips its trim - retrim that joint.");
  Serial.println("--- one servo at a time, +/-30 deg ---");
  Serial.println("  1  left leg   2  right leg   3  left foot   4  right foot");
  Serial.println("--- full travel, 0-180 in 5 deg steps, any key aborts ---");
  Serial.println("  5  left foot   6  right foot   (hold him off the bench)");
  Serial.println("Legs (a/z, k/m): trim these with Otto standing. The body is");
  Serial.println("free to tilt, so you see the change straight away.");
  Serial.println("Feet (s/x, n/,): LIFT HIM OFF THE FLOOR first. A foot with");
  Serial.println("his weight on it can't rotate, so the servo stalls and the");
  Serial.println("keypresses look like they do nothing. Trims past about 10");
  Serial.println("are the sign you trimmed a joint that couldn't move - press");
  Serial.println("c and start that pair again.");
  Serial.println("Then stand him up and press f.");
}

void handleKey(char c) {
  bool trimmed = true;
  bool gaited = false;
  bool flipped = false;

  switch (c) {
    // Moves. Every one ends at home so the next capture starts from square.
    case 'h': bot.home(); Serial.println("home"); return;
    // Sway is the walk's lean with the hips parked - the cleanest test of
    // ankle direction. Leaning side to side, feet staying flat on the floor,
    // is right. Feet tipping onto heels/toes while the body stays put means
    // one ankle is mirrored - see the menu.
    case 'w': bot.swing(2, 1000, 20); bot.home(); Serial.println("sway"); return;
    case 'f': bot.walk(2, gaitPeriodMs, FORWARD);  bot.home(); Serial.println("forward"); return;
    case 'b': bot.walk(2, gaitPeriodMs, BACKWARD); bot.home(); Serial.println("back"); return;
    case 'l': bot.turn(2, gaitPeriodMs, LEFT);     bot.home(); Serial.println("left"); return;
    case 'r': bot.turn(2, gaitPeriodMs, RIGHT);    bot.home(); Serial.println("right"); return;
    case 'j': bot.jump(1, 500);          bot.home(); Serial.println("jump"); return;

    // Gait tuning. Clamped so a held key can't ask a foot to fold under the
    // body; turn bias stops at 0 because a negative amplitude has no meaning
    // to the oscillator.
    case 'e': hipSwing  = min(hipSwing + 2, 45);  gaited = true; break;
    case 'd': hipSwing  = max(hipSwing - 2, 5);   gaited = true; break;
    case 't': footRoll = min(footRoll + 2, 40); gaited = true; break;
    case 'g': footRoll = max(footRoll - 2, 5);  gaited = true; break;
    case 'y': footLift = min(footLift + 1, 15); gaited = true; break;
    case 'u': footLift = max(footLift - 1, 0);  gaited = true; break;
    case 'i': turnBias = min(turnBias + 2, 45); gaited = true; break;
    case 'o': turnBias = max(turnBias - 2, 0);  gaited = true; break;
    case '8': gaitPeriodMs    = min(gaitPeriodMs + 100, 3000); gaited = true; break;
    case '7': gaitPeriodMs    = max(gaitPeriodMs - 100, 400);  gaited = true; break;
    case 'G': hipSwing = 30; footRoll = 20; footLift = 4; turnBias = 10; gaitPeriodMs = 1000;
              gaited = true; break;

    // Direction flips, shift + the servo's sweep number.
    case '!': directionFlips ^= 1; flipped = true; break;
    case '@': directionFlips ^= 2; flipped = true; break;
    case '#': directionFlips ^= 4; flipped = true; break;
    case '$': directionFlips ^= 8; flipped = true; break;

    // One servo at a time, +/-30 degrees. Far bigger than any trim, so there's
    // no arguing about whether it moved.
    case '1': sweepOne(SERVO_LEFT_LEG,   "left leg (yaw)");    return;
    case '2': sweepOne(SERVO_RIGHT_LEG,  "right leg (yaw)");   return;
    case '3': sweepOne(SERVO_LEFT_FOOT,  "left foot (roll)");  return;
    case '4': sweepOne(SERVO_RIGHT_FOOT, "right foot (roll)"); return;

    // Full travel, one foot at a time, slowly. Press any key to stop it.
    case '5': sweepRange(SERVO_LEFT_FOOT,  trimLeftFoot,  "left foot (roll)");  return;
    case '6': sweepRange(SERVO_RIGHT_FOOT, trimRightFoot, "right foot (roll)"); return;

    // Servos idle warm and draw current even standing still. Cutting them is
    // the quick way to check whether a brownout is the legs' fault.
    case '0': bot.detachServos(); Serial.println("detached - servos limp"); return;
    case 'p': printTrims(); printGait(); printInvert(); return;
    case '?': showMenu(); return;

    // Start over. A trim that crept past about 10 usually means the joint
    // wasn't free to move and the keypresses went nowhere - see the note in
    // showMenu() about holding the feet off the floor.
    case 'c': trimLeftLeg = trimRightLeg = trimLeftFoot = trimRightFoot = 0; break;

    // Trims. Otto's convention: positive lifts the joint.
    case 'a': trimLeftLeg++; break;
    case 'z': trimLeftLeg--; break;
    case 'k': trimRightLeg++; break;
    case 'm': trimRightLeg--; break;
    case 's': trimLeftFoot++; break;
    case 'x': trimLeftFoot--; break;
    case 'n': trimRightFoot++; break;
    case ',': trimRightFoot--; break;

    default: trimmed = false; break;
  }

  if (gaited) {
    bot.setGait(hipSwing, footRoll, footLift, turnBias);
    saveGait();
    printGait();
    return;
  }

  if (flipped) {
    applyInvert();
    saveInvert();
    printInvert();
    standStill();  // re-square: the flipped joint's trim now acts mirrored
    return;
  }

  if (!trimmed) return;

  bot.setTrims(trimLeftLeg, trimRightLeg, trimLeftFoot, trimRightFoot);
  standStill();
  saveTrims();
  printTrims();
}

// Drive one servo through a swing far bigger than any trim, so there's no
// doubt about whether it responded. moveSingleServo() takes the same route a
// trim change does - it attaches if needed and applies the trim - so if a sweep
// moves the joint and a trim press doesn't, the difference is load, not code.
//
// Run it twice: once with Otto standing, once holding him clear of the bench.
void sweepOne(int servoIndex, const char *name) {
  Serial.printf("sweeping %s: 90 -> 60 -> 120 -> 90\n", name);
  const int stops[3] = {60, 120, 90};
  for (int i = 0; i < 3; i++) {
    bot.moveSingleServo(servoIndex, stops[i]);
    delay(600);
  }
  Serial.println("done - did it move?");
}

// The whole travel of one joint, 5 degrees at a time, so you can watch where
// it actually stops. 90 down to 0, up to 180, back to 90 - about twenty
// seconds. Any keypress aborts and parks it at 90.
//
// Hold Otto clear of the bench for this. On the floor a roll servo is trying
// to tip his whole weight onto one foot edge and will just stall.
//
// The angle printed is what the gait asks for; the servo is sent that plus the
// trim, which is why both are shown. A trim of 22 means 180 is really 202,
// which ESP32Servo clamps back to 180 - so a big trim eats one end of the
// range. Press c to zero the trims first if you want the honest travel.
void sweepRange(int servoIndex, int trim, const char *name) {
  Serial.printf("sweeping %s across full travel, trim %+d. Any key stops.\n",
                name, trim);

  // Down from centre, up to the far end, back to centre.
  const int waypoints[4] = {90, 0, 180, 90};

  for (int leg = 0; leg < 3; leg++) {
    int from = waypoints[leg], to = waypoints[leg + 1];
    int step = from < to ? 5 : -5;
    for (int angle = from; step > 0 ? angle <= to : angle >= to; angle += step) {
      if (Serial.available()) {
        Serial.read();
        bot.moveSingleServo(servoIndex, 90);
        Serial.println("stopped, back to 90");
        return;
      }
      bot.moveSingleServo(servoIndex, angle);
      Serial.printf("  %3d  (servo sees %d)\n", angle, angle + trim);
      delay(120);
    }
  }
  Serial.println("done - note the angles where it stopped moving or buzzed");
}

// Straight to 90 on all four, no gait. This is the pose you judge trims
// against - Otto.home() adds a foot offset that muddies it.
void standStill() {
  const int square[SERVO_COUNT] = {90, 90, 90, 90};
  bot.moveServos(300, square);
}

void loadTrims() {
  prefs.begin("otto-cal", true);
  // NVS keys are Otto's own short names and must match the ones OttoWalk and
  // OttoFinder read: YL/YR are yaw (the hips), RL/RR are roll (the ankles).
  trimLeftLeg = prefs.getInt("YL", 0);
  trimRightLeg = prefs.getInt("YR", 0);
  trimLeftFoot = prefs.getInt("RL", 0);
  trimRightFoot = prefs.getInt("RR", 0);
  hipSwing = prefs.getInt("GH", 30);
  footRoll = prefs.getInt("GF", 20);
  footLift = prefs.getInt("GL", 4);
  turnBias = prefs.getInt("GW", 10);
  gaitPeriodMs = prefs.getInt("GT", 1000);
  directionFlips = prefs.getInt("INV", 0);
  prefs.end();
}

void saveTrims() {
  prefs.begin("otto-cal", false);
  prefs.putInt("YL", trimLeftLeg);
  prefs.putInt("YR", trimRightLeg);
  prefs.putInt("RL", trimLeftFoot);
  prefs.putInt("RR", trimRightFoot);
  prefs.end();
}

void printTrims() {
  Serial.printf("trims -> left leg %d | right leg %d | left foot %d | right foot %d\n",
                trimLeftLeg, trimRightLeg, trimLeftFoot, trimRightFoot);
}

void saveGait() {
  prefs.begin("otto-cal", false);
  prefs.putInt("GH", hipSwing);
  prefs.putInt("GF", footRoll);
  prefs.putInt("GL", footLift);
  prefs.putInt("GW", turnBias);
  prefs.putInt("GT", gaitPeriodMs);
  prefs.end();
}

void printGait() {
  Serial.printf("gait -> hip %d | foot %d | lift %d | turn bias %d | period %dms\n",
                hipSwing, footRoll, footLift, turnBias, gaitPeriodMs);
}

void applyInvert() {
  bot.setInvert(directionFlips & 1, directionFlips & 2, directionFlips & 4, directionFlips & 8);
}

void saveInvert() {
  prefs.begin("otto-cal", false);
  prefs.putInt("INV", directionFlips);
  prefs.end();
}

void printInvert() {
  Serial.printf("direction -> left leg %s | right leg %s | left foot %s | right foot %s\n",
                directionFlips & 1 ? "FLIPPED" : "stock", directionFlips & 2 ? "FLIPPED" : "stock",
                directionFlips & 4 ? "FLIPPED" : "stock", directionFlips & 8 ? "FLIPPED" : "stock");
}
