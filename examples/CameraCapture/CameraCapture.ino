//-- Updated: 2026-08-24 01:08
//----------------------------------------------------------------
//-- Camera - the simplest thing that takes a picture
//--
//-- Takes a photo every two seconds and prints its size to the Serial
//-- Monitor. It never shows you the picture - that needs a network or an
//-- SD card, which would stop this being simple - but it proves the camera
//-- answers and produces real photos. To actually SEE pictures, the full
//-- OttoFinder streams every frame to its web dashboard.
//--
//-- HOW THE CAMERA WORKS
//-- The camera module (an OV2640) does most of the work itself: told to
//-- take a photo, it hands back a finished JPEG - the same format as the
//-- files a phone camera makes. The photo lands in a FRAME BUFFER, a chunk
//-- of memory the driver owns and lends to us. We look at it, print its
//-- size, and give it back. Forgetting to give it back is THE classic
//-- camera bug - after a few frames there's no memory left to lend and
//-- captures start failing.
//--
//-- Photos are too big for the chip's ordinary memory, so they go in
//-- PSRAM - an extra memory chip on this board. It's switched OFF by
//-- default: set Tools > PSRAM > "OPI PSRAM" in the Arduino IDE before
//-- uploading, or the camera will fail to start.
//--
//-- There is no wiring to do: the camera clips onto the XIAO on the Sense
//-- expansion board, and its many pin assignments come from camera_pins.h,
//-- which this library provides.
//--
//-- WHAT YOU SHOULD SEE (Serial Monitor, 115200 baud)
//--   800x600  33421 bytes  87ms  ok
//--   800x600  35112 bytes  62ms  ok
//-- one line every two seconds. The byte count changing between frames is
//-- normal - busy, detailed scenes make bigger JPEG files than blank walls,
//-- so point it at different things and watch the number move.
//--
//-- IF IT FAILS
//--   "no PSRAM"          -> set Tools > PSRAM > OPI PSRAM, upload again
//--   "camera init failed" -> the Sense board or the camera's ribbon cable
//--                           isn't seated; press them home and reset
//----------------------------------------------------------------
#include <Arduino.h>
#include "esp_camera.h"   // the camera driver
#include "camera_pins.h"  // which chip pin each camera wire is on (from this library)

// setup() runs ONCE when the board powers on or resets.
void setup() {
  // Start the serial connection so the board can print to your computer's
  // Serial Monitor.
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== camera example - one capture every 2s ===");

  // No PSRAM means nowhere to put a photo - stop now with a clear message
  // rather than a confusing failure later. while(true) sits forever so the
  // error stays visible.
  if (!psramFound()) {
    Serial.println("no PSRAM - set Tools > PSRAM > OPI PSRAM and re-upload");
    while (true) delay(1000);
  }

  // Describe the camera setup. This struct is a long list of settings
  // handed to the driver in one go. The pin_ lines just copy names from
  // camera_pins.h - board wiring, not choices. The choices are at the end.
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;  // which internal timer makes the
  config.ledc_timer = LEDC_TIMER_0;      // camera's 20MHz clock signal
  config.pin_d0 = Y2_GPIO_NUM;           // d0-d7: the 8 wires the picture
  config.pin_d1 = Y3_GPIO_NUM;           // data arrives on
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;       // the clock we send the camera
  config.pin_pclk = PCLK_GPIO_NUM;       // the clock it sends back with data
  config.pin_vsync = VSYNC_GPIO_NUM;     // "new frame starts here" marker
  config.pin_href = HREF_GPIO_NUM;       // "this data is a real row" marker
  config.pin_sccb_sda = SIOD_GPIO_NUM;   // a little I2C-style channel for
  config.pin_sccb_scl = SIOC_GPIO_NUM;   // sending the camera settings
  config.pin_pwdn = PWDN_GPIO_NUM;       // power-down control
  config.pin_reset = RESET_GPIO_NUM;     // reset control
  config.xclk_freq_hz = 20000000;        // run the camera at 20MHz

  // The actual choices:
  config.pixel_format = PIXFORMAT_JPEG;  // hand us finished JPEGs
  config.frame_size = FRAMESIZE_SVGA;    // 800x600 pixels
  config.jpeg_quality = 12;              // 0-63, LOWER number = better quality
  config.fb_count = 2;                   // two frame buffers: one fills while
                                         // we read the other
  config.fb_location = CAMERA_FB_IN_PSRAM;  // photos live in the big memory
  config.grab_mode = CAMERA_GRAB_LATEST;    // always hand us the newest frame

  // Start the camera with those settings.
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("camera init failed: 0x%x - is the Sense board seated?\n", err);
    while (true) delay(1000);
  }
  Serial.println("camera up - capturing");
}

// loop() runs over and over, forever: take a photo, report it, wait 2s.
void loop() {
  uint32_t started = millis();  // millis() = milliseconds since power-on;
                                // noting it before and after times the capture

  // Ask for a photo. We get back a pointer to the frame buffer: fb->buf is
  // the JPEG data itself, fb->len its size in bytes, fb->width/height the
  // picture's dimensions.
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) {
    Serial.println("capture failed");
  } else {
    // Sanity-check the data: every valid JPEG file starts with the two
    // bytes FF D8. Anything else means we got garbage, not a photo.
    bool ok = fb->len > 2 && fb->buf[0] == 0xFF && fb->buf[1] == 0xD8;
    Serial.printf("%ux%u  %u bytes  %lums  %s\n", fb->width, fb->height,
                  (unsigned)fb->len, millis() - started, ok ? "ok" : "BAD FRAME");

    // Give the buffer back so the driver can reuse it. ALWAYS do this once
    // per successful capture - see the header for why.
    esp_camera_fb_return(fb);
  }
  delay(2000);
}

//-- TRY CHANGING
//--   delay(2000)      -> 250 for four photos a second - watch the capture
//--                       time in the printout
//--   frame_size       -> FRAMESIZE_QVGA (320x240, small and fast) or
//--                       FRAMESIZE_UXGA (1600x1200, the sensor's maximum)
//--   jpeg_quality     -> 4 (bigger files, finer detail) or 40 (small, blocky)
//--   point it at things -> a detailed scene against a blank wall can double
//--                       the byte count. Why? JPEG only spends bytes where
//--                       there's detail to describe
