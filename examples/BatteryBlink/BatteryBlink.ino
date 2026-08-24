//-- Updated: 2026-08-13 19:47
//----------------------------------------------------------------
//-- Battery bring-up blink - no peripherals, no WiFi, no servos
//-- Proves a freshly soldered cell can actually run the board.
//--
//--   File > Examples > OttoFinder > BatteryBlink, Upload, unplug USB
//--
//-- Flash it over USB, then pull the cable. If the onboard LED keeps blinking
//-- on battery alone, the cell, the solder joints and the BAT pads are all fine
//-- and you can move on to peripherals.
//--
//-- Two LEDs, deliberately out of phase:
//--   onboard  GPIO21, the small orange one next to the USB socket
//--   external pad D6 (GPIO43), for the LED you plug in second
//-- When both are wired, one is lit while the other is dark. That single fact
//-- separates "my LED is dead" from "my pin is dead" without any test gear.
//--
//-- The onboard LED is ACTIVE LOW. Its anode sits on 3V3 and GPIO21 sinks the
//-- current, so digitalWrite(LED_BUILTIN, LOW) lights it and HIGH puts it out.
//-- Getting this backwards is the usual reason a blink sketch looks like it
//-- does nothing - it is blinking, just inverted, and 90% duty reads as "on".
//-- ledOnboard() below hides the inversion so the rest of the code can talk
//-- about on and off meaning on and off.
//--
//-- External LED wiring, when you get to it:
//--   D6 -> resistor 220R to 1k -> LED anode (long leg)
//--   LED cathode (short leg, flat side of the rim) -> GND
//-- The resistor is not optional. An ESP32 pad is rated 20mA and an LED across
//-- 3.3V with nothing limiting it will pull far more, which damages the pad
//-- rather than blowing the LED - a quiet failure you find out about later.
//--
//-- D6 is also UART0 TX. Serial is on native USB here (ARDUINO_USB_CDC_ON_BOOT),
//-- so nothing in this sketch uses the UART, but the ROM bootloader still prints
//-- its startup banner on that pad before any sketch runs. Expect a short
//-- flicker at power-up. That flicker is a free extra signal: see it, and you
//-- know the chip got far enough to boot.
//--
//-- Boot signature: three fast flashes, then the 1Hz heartbeat. On USB you can
//-- read resets in the monitor; on battery you cannot, so watch for the triple
//-- flash. Seeing it repeat every couple of seconds means the board is resetting
//-- in a loop, which on a battery test is nearly always the cell browning out
//-- under load - undercharged, too small, or a joint with resistance in it.
//--
//-- Telling failures apart:
//--   nothing at all, USB unplugged  -> no power reaching the board. Check BAT+
//--     and BAT- are not swapped and that both joints are wetted, not just
//--     tacked on. A cold joint conducts enough to charge and not enough to run.
//--   works on USB, dead on battery   -> the cell or the joints, not the sketch.
//--   repeating triple flash          -> brownout. Charge the cell fully and
//--     retry before suspecting anything else.
//--   onboard blinks, D6 does not     -> LED backwards, or the resistor leg is
//--     not in the rail it looks like it is in. Try the LED reversed first;
//--     it is the single most common cause and it cannot hurt anything.
//--
//-- The red charge LED is wired to the charger chip, not to a GPIO. Nothing
//-- here can change it and its state says nothing about whether your sketch is
//-- running.
//--
//-- Running from a multi-cell pack instead of a LiPo
//--
//-- A 4xNiMH pack (4.8V nominal, ~5.6V straight off the charger, ~4.0V flat)
//-- is the sane way to get a 5V rail on this robot, because the LCD and the
//-- audio amp both want one and the XIAO cannot make it - its 5V pad is USB
//-- VBUS, an input.
//--
//--   pack + -> 5V pad. This feeds the onboard 3V3 regulator, same as USB.
//--   pack - -> GND
//--
//-- NEVER put a pack on BAT+/BAT-. Those pads are a single-cell LiPo charger,
//-- not a power input. Presenting 4.8V to a charger whose job is to raise a
//-- cell to 4.2V damages the charger, the pack, or both, and NiMH does not
//-- want a LiPo charge profile in the first place.
//--
//-- Do not run USB and the pack at the same time. The 5V pad IS VBUS - there
//-- is no isolation on it - so the two supplies end up connected, and whichever
//-- sits higher back-feeds the other. Unplug one, or fit a Schottky in the
//-- pack's positive lead so it can never push current into the host.
//--
//-- Bring the pack up on this sketch before anything else hangs off it. Same
//-- reasoning as the whole file: prove the power path with two LEDs and no
//-- peripherals, then add peripherals knowing the supply is not the variable.
//----------------------------------------------------------------
#include <Arduino.h>

// The XIAO ESP32S3 variant defines this as 21. Spelled out anyway so the sketch
// still builds if it is ever compiled for a board that does not.
#ifndef LED_BUILTIN
#define LED_BUILTIN 21
#endif

#define EXT_LED 43  // pad D6, marked spare in the pin map

// Half-period. 500ms gives one full on-off cycle a second, slow enough to count
// by eye and fast enough that a stall is obvious.
#define BLINK_MS 500

// Reports at a slower cadence than it blinks - one line a second scrolls the
// monitor for no benefit.
#define REPORT_MS 5000

static uint32_t lastToggle = 0;
static uint32_t lastReport = 0;
static bool lit = false;

// Hides the active-low inversion. Everywhere else, true means lit.
static void ledOnboard(bool on) {
  digitalWrite(LED_BUILTIN, on ? LOW : HIGH);
}

// Wired the ordinary way round, so no inversion.
static void ledExternal(bool on) {
  digitalWrite(EXT_LED, on ? HIGH : LOW);
}

// Three fast flashes on both LEDs. Visible without a serial monitor, which is
// the whole point once the USB cable is out.
static void bootSignature() {
  for (int i = 0; i < 3; i++) {
    ledOnboard(true);
    ledExternal(true);
    delay(80);
    ledOnboard(false);
    ledExternal(false);
    delay(120);
  }
  delay(400);  // a gap, so a reset loop reads as distinct bursts
}

// Why the chip last started. POWERON is a clean boot or a battery being
// connected; BROWNOUT on a battery test means the cell sagged below the
// regulator's floor under load and is the answer you are looking for.
static const char *resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_BROWNOUT: return "BROWNOUT - the supply sagged";
    case ESP_RST_TASK_WDT:
    case ESP_RST_INT_WDT:
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_DEEPSLEEP: return "woke from deep sleep";
    default:               return "unknown";
  }
}

void setup() {
  // Both pins go to a known state before anything else. An output left as an
  // input floats, and a floating pad with an LED on it glows dimly at random.
  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(EXT_LED, OUTPUT);
  ledOnboard(false);
  ledExternal(false);

  bootSignature();

  Serial.begin(115200);
  // Native USB CDC needs a moment before it is readable. Not waited on with
  // while(!Serial) - on battery there is no host to enumerate against and that
  // loop would never exit, leaving the board dark for the test that matters.
  delay(2000);

  Serial.println();
  Serial.println("=== battery bring-up blink ===");
  Serial.printf("[SYS] last reset: %s\n", resetReason());
  Serial.printf("[SYS] onboard LED on GPIO%d (active low), external on D6/GPIO%d\n",
                LED_BUILTIN, EXT_LED);
  Serial.println("[SYS] unplug USB now - the LED should keep blinking");
}

void loop() {
  uint32_t now = millis();

  if (now - lastToggle >= BLINK_MS) {
    lastToggle = now;
    lit = !lit;
    ledOnboard(lit);
    // Antiphase, so at a glance you can see both pins are being driven rather
    // than one LED picking up stray light from the other.
    ledExternal(!lit);
  }

  if (now - lastReport >= REPORT_MS) {
    lastReport = now;
    // Uptime is the useful number: if it keeps restarting near the same value,
    // something is resetting the board on a schedule rather than at random.
    Serial.printf("[SYS] up %lus, still blinking\n", now / 1000);
  }

  delay(5);
}
