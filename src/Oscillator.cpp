//--------------------------------------------------------------
//-- Oscillator - drives one servo along a sine wave. See Oscillator.h.
//--
//-- Derived from OttoDIYLib 13.0.0 (GPL-3.0). Original concept:
//-- Juan Gonzalez-Gomez (Obijuan), Dec 2011. See OTTO_LIB_CHANGES.md.
//--------------------------------------------------------------
#include "Oscillator.h"

#include <Arduino.h>

void Oscillator::attach(int pin) {
  if (servo.attached()) return;

  //-- Attach at centre, so a servo that has just been powered up does not
  //-- lurch to wherever it was left.
  servo.attach(pin);
  positionDeg = 90;
  servo.write(90);
}

void Oscillator::detach() {
  if (servo.attached()) servo.detach();
}

void Oscillator::writeAtPhase(double phase) {
  write(round(amplitudeDeg * sin(phase + phaseOffsetRad) + offsetDeg) + 90);
}

void Oscillator::write(int degrees) {
  positionDeg = degrees;

  //-- Trim and reversal are applied here, at the last moment before the
  //-- hardware, so gaits, posed moves and the gait entry pose all agree about
  //-- which way is which. positionDeg stays in the logical frame.
  int command = positionDeg + trimDeg;
  if (isReversed) command = 180 - command;
  servo.write(command);
}
