//--------------------------------------------------------------
//-- Oscillator - drives one servo along a sine wave
//--
//-- Derived from OttoDIYLib 13.0.0 (GPL-3.0). Original concept:
//-- Juan Gonzalez-Gomez (Obijuan), Dec 2011. See OTTO_LIB_CHANGES.md.
//--
//-- A gait is four of these sharing a period, each with its own amplitude,
//-- centre offset and starting phase. The caller supplies the phase - see
//-- writeAtPhase() - so all four servos are guaranteed to agree about where in
//-- the cycle they are, and the cycle stays locked to the wall clock.
//--
//-- Two per-servo corrections are applied at the last moment before the
//-- hardware, so the gait maths never has to know about either:
//--   trim      a fixed offset for however the horn seated on the spline
//--   reversed  a mirror about 90, for a joint built the opposite hand
//--------------------------------------------------------------
#ifndef Oscillator_h
#define Oscillator_h

#include <ESP32Servo.h>

//-- Degrees to radians. The gait tables are written in degrees because that is
//-- how you think about a joint; the sine needs radians.
#ifndef DEG2RAD
#define DEG2RAD(deg) (((deg) * M_PI) / 180)
#endif

class Oscillator {
 public:
  void attach(int pin);
  void detach();

  //-- Calibration, set once and left alone. Both survive detach/attach.
  void setTrim(int degrees) { trimDeg = degrees; }
  int trim() { return trimDeg; }
  void setReversed(bool reversed) { isReversed = reversed; }

  //-- Wave shape. Amplitude is the peak swing either side of the offset, and
  //-- phaseOffset is where in the cycle this servo starts, in radians.
  void setAmplitude(int degrees) { amplitudeDeg = degrees; }
  void setOffset(int degrees) { offsetDeg = degrees; }
  void setPhaseOffset(double radians) { phaseOffsetRad = radians; }

  //-- Drive the servo to where the wave says it should be at `phase` radians.
  //-- The caller owns the phase, which is what keeps four servos in step and
  //-- lets a gait land exactly on the end of a cycle.
  void writeAtPhase(double phase);

  //-- Straight to an angle, ignoring the wave. 90 is centre.
  void setPosition(int degrees) { write(degrees); }
  int position() { return positionDeg; }

 private:
  void write(int degrees);

  Servo servo;

  //-- Wave parameters, degrees except where noted.
  int amplitudeDeg = 45;
  int offsetDeg = 0;
  double phaseOffsetRad = 0;

  //-- Last commanded angle, in the logical frame - i.e. before trim and before
  //-- any reversal. position() reports this, so the gait maths and the caller
  //-- both see the angle they asked for rather than what the servo was sent.
  int positionDeg = 90;

  int trimDeg = 0;
  bool isReversed = false;
};

#endif
