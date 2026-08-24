//-- Updated: 2026-08-24 22:17
//----------------------------------------------------------------
//-- LCD - the simplest thing that shows text
//--
//-- Prints "Hello, Otto!" on the top line, and a counter on the bottom line
//-- that ticks up once a second - so you can tell at a glance that the
//-- display is alive and still being updated, not frozen. For fault-finding
//-- (is it wiring? power? the wrong address?) this folder's README.md
//-- has the symptom-by-symptom table.
//--
//-- HOW THE DISPLAY WORKS
//-- This is a 16x2 character LCD: 2 rows of 16 characters, and it can only
//-- show characters, not pictures. The I2C interface is built in - four
//-- pins (GND, VCC, SDA, SCL) come straight out of the module's side. I2C
//-- is a two-wire connection (SDA carries the data, SCL carries a clock
//-- tick that keeps both ends in step). Many devices can share those same
//-- two wires, so each one has an ADDRESS - a number that says who is being
//-- spoken to. Most of these modules answer at 0x27, some at 0x3F. (Numbers
//-- starting 0x are hexadecimal - base 16.)
//--
//-- WIRING - LCD to the XIAO ESP32S3 Sense:
//--   SDA -> pad D4
//--   SCL -> pad D5
//--   VCC -> 5V pad (VUSB - only live while USB is plugged in)
//--   GND -> GND pad
//--
//-- WHAT YOU SHOULD SEE
//-- The backlight comes on, the top line says "Hello, Otto!" and the bottom
//-- line counts: "alive for 0s", "alive for 1s", ... The Serial Monitor
//-- (Tools > Serial Monitor, 115200 baud) narrates what's happening.
//--
//-- IF THE SCREEN IS BLANK
//--   backlight OFF -> it has no power, or SDA/SCL are swapped. Check the
//--     wiring, and check the Serial Monitor - the sketch prints an error
//--     if nothing answers at the address.
//--   backlight ON but no text -> almost always POWER. This module has no
//--     contrast screw to turn - it needs 5V on VCC; the 3V3 pin and a 3.7V
//--     battery are both too low. See this folder's README.md about pull-up
//--     resistors before wiring 5V.
//----------------------------------------------------------------
#include <Arduino.h>
#include <Wire.h>                    // the I2C library
#include <LiquidCrystal_PCF8574.h>   // drives the LCD's built-in I2C chip

// The pads printed on the XIAO board (D4, D5) are not the numbers the chip
// uses inside (GPIO numbers) - the code needs the GPIO numbers.
#define LCD_SDA 5  // pad D4
#define LCD_SCL 6  // pad D5
#define LCD_ADDR 0x27  // the display's I2C address - try 0x3F if 0x27 finds nothing

// The display object - our handle for talking to the screen.
LiquidCrystal_PCF8574 lcd(LCD_ADDR);

// setup() runs ONCE when the board powers on or resets.
void setup() {
  // Start the serial connection so the board can print messages to your
  // computer's Serial Monitor.
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== LCD example - hello plus a ticking counter ===");

  // Start I2C on our two chosen pins.
  Wire.begin(LCD_SDA, LCD_SCL);

  // The LCD needs about 40ms after power-up before it will listen, and this
  // board boots faster than that - so wait, rather than race it.
  delay(100);
  lcd.begin(16, 2);       // wake the display up: 16 columns, 2 rows
  Wire.setClock(100000);  // talk at a relaxed speed - loose jumper wires
                          // become unreliable at the faster default

  // Did anything actually answer at that address? If not, say so and stop -
  // while(true) just sits here forever so the error stays on screen.
  if (!lcd.isConnected()) {
    Serial.printf("nothing at 0x%02X - try 0x3F, and check SDA/SCL aren't swapped\n",
                  LCD_ADDR);
    while (true) delay(1000);
  }

  lcd.setBacklight(255);  // backlight fully on (0 would be off)
  lcd.clear();            // wipe the screen and put the cursor top-left
  lcd.setCursor(0, 0);    // column 0, row 0 - the top-left corner
  lcd.print("Hello, Otto!");
  Serial.println("display up - the second line counts seconds");
}

// loop() runs over and over, forever. Each pass prints the counter and
// waits one second, so the bottom line ticks like a clock.
void loop() {
  // 'static' means this variable keeps its value between passes through
  // loop() instead of starting from 0 every time.
  static uint32_t seconds = 0;

  lcd.setCursor(0, 1);  // column 0, row 1 - the start of the bottom line
  lcd.print("alive for ");
  lcd.print(seconds++);  // print the number, then add 1 for next time
  lcd.print("s");
  delay(1000);  // one second, in milliseconds
}

//-- TRY CHANGING
//--   the "Hello, Otto!" text  -> anything up to 16 characters
//--   setCursor(0, 1)          -> (5, 1) starts the text 5 columns in
//--   delay(1000)              -> 100 to count ten times as fast
//--   setBacklight(255)        -> 0 - text with no glow, still readable
//--                               in good light
