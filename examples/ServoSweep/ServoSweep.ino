//-- Updated: 2026-08-24 00:26
//----------------------------------------------------------------
//-- Servo - the simplest thing that moves
//--
//-- Sweeps ONE servo slowly from side to side, forever. No Otto library,
//-- no walking - just one motor and a horn you can watch. For all four
//-- servos, calibration and walking, see the OttoLegsCalibrate and OttoWalk examples.
//--
//-- HOW A SERVO WORKS
//-- A hobby servo is a motor that goes to the angle you ask for and holds
//-- it. You don't control speed or direction directly - you say "go to 90
//-- degrees" and it goes. The range is 0 to 180, so 90 is the middle.
//-- Inside the signal wire, the board repeats a tiny pulse 50 times a
//-- second; the WIDTH of that pulse is the angle. The ESP32Servo library
//-- does all of that - you just call servo.write(angle).
//--
//-- WIRING - SG90 servo to the XIAO ESP32S3 Sense:
//--   orange wire (signal) -> pad D0   (or change SERVO_PIN below)
//--   red wire    (power)  -> 5V pad
//--   brown wire  (ground) -> GND pad
//--
//-- WHAT YOU SHOULD SEE
//-- The horn centres, then sweeps smoothly left and right about 30 degrees
//-- each way, over and over. Open Tools > Serial Monitor at 115200 baud to
//-- see the messages the board prints.
//--
//-- IF NOTHING MOVES
//-- Check the signal wire really is on D0, and that the servo's red and
//-- brown wires have power and ground. A servo with no power is silent and
//-- limp; a servo with power but no signal usually holds stiff but still.
//--
//-- LIBRARY NOTE: install ESP32Servo version 3.0.9 exactly - do not update.
//-- Newer versions have a bug that sends some servos' signals to the wrong
//-- pins (see OTTO_LIB_CHANGES.md).
//----------------------------------------------------------------
#include <Arduino.h>
#include <ESP32Servo.h>

// The pads printed on the XIAO board (D0, D1...) are not the same numbers
// the chip uses inside (GPIO numbers). Pad D0 is GPIO 1, and the GPIO
// number is the one the code needs.
#define SERVO_PIN 1  // pad D0

// The servo object - our handle for talking to this one motor.
Servo servo;

// setup() runs ONCE when the board powers on or resets.
void setup() {
  // Start the serial connection to your computer, so the board can print
  // messages you can read in the Serial Monitor (at this same 115200 rate).
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== servo example - one servo sweeping ===");

  // ESP32-specific housekeeping: the chip has 4 internal timers that can
  // make servo pulses, and the camera uses timer 0 for its clock. These
  // lines tell the library "use timers 1-3, leave 0 alone". The camera
  // isn't in this sketch, but the habit prevents a very confusing bug the
  // day your project uses both.
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);

  servo.setPeriodHertz(50);            // 50 pulses/second - the standard for hobby servos
  servo.attach(SERVO_PIN, 500, 2400);  // start sending pulses; 500-2400 is the
                                       // pulse-width range (microseconds) an SG90 expects
  servo.write(90);                     // go to the middle
  Serial.println("centred at 90 - sweeping 60 to 120");
  delay(1000);  // one second to watch it sit still at centre
}

// loop() runs over and over, forever, as fast as it can - which here is
// slowed right down by the delays, so you can watch the movement.
void loop() {
  // Count up from 60 to 120 in steps of 5 degrees. Each write() sends the
  // servo to that angle; the 100ms pause between steps is what makes the
  // sweep slow and smooth instead of one sudden jump.
  for (int angle = 60; angle <= 120; angle += 5) {
    servo.write(angle);
    delay(100);  // milliseconds - smaller number = faster sweep
  }
  // And back down again.
  for (int angle = 120; angle >= 60; angle -= 5) {
    servo.write(angle);
    delay(100);
  }
  Serial.println("swept 60 -> 120 -> 60");
}

//-- TRY CHANGING
//--   the delay(100)     -> 20 for a fast sweep, 300 for slow motion
//--   the 60 and 120     -> 0 and 180 for full travel (hold the servo -
//--                         a loaded joint can jam at the extremes)
//--   the step size (5)  -> 1 for silky-smooth, 30 for robot-jerky
//--   SERVO_PIN          -> 2 (pad D1), 3 (pad D2) or 4 (pad D3) to test
//--                         Otto's other three servos one at a time
