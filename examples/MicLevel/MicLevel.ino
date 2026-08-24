//-- Updated: 2026-08-24 01:09
//----------------------------------------------------------------
//-- Microphone - the simplest thing that hears
//--
//-- Prints a sound-level bar in the Serial Monitor, ten times a second.
//-- Talk, and the bar should jump; go quiet, and it should fall back to a
//-- cell or two. It never records anything - recording and playback is the
//-- full OttoFinder's job, which sends what it hears to its server.
//--
//-- HOW THE MIC WORKS
//-- A microphone turns sound into numbers: the board reads 16,000 samples
//-- (measurements) every second, and each sample says how far the air
//-- pressure was pushed at that instant. Loud sound = big numbers, silence
//-- = numbers near zero. This sketch grabs a tenth of a second of samples
//-- at a time, finds the biggest one (the PEAK), and draws it as a bar.
//--
//-- There is no wiring to do: the mic is a tiny hole on the Sense camera
//-- board that clips onto the XIAO. It's a "PDM" type mic, which the chip's
//-- I2S audio hardware reads for us - the details are in setup(), but you
//-- don't need to understand them to use it.
//--
//-- WHAT YOU SHOULD SEE (Serial Monitor, 115200 baud)
//--   quiet room:   [#.......................................] peak   180
//--   talking:      [############............................] peak  1400
//--   clapping:     [########################################] peak  9000
//--
//-- IF THE BAR NEVER MOVES
//-- A flat bar while you talk means the mic isn't hearing you: check the
//-- Sense expansion board is clipped on firmly. A bar that is always FULL
//-- usually means electrical noise - try a different USB cable or port.
//----------------------------------------------------------------
#include <Arduino.h>
#include "driver/i2s.h"  // the chip's built-in audio-input driver

// Where the mic is connected inside the Sense board - fixed, not wiring
// you can change.
#define MIC_CLK_PIN 42
#define MIC_DATA_PIN 41
#define SAMPLE_RATE 16000  // samples per second

// Room for 1600 samples = one tenth of a second of sound per bar.
// int16_t means each sample is a 16-bit whole number (-32768 to 32767).
static int16_t samples[1600];

// setup() runs ONCE when the board powers on or resets.
void setup() {
  // Start the serial connection so the board can print to your computer's
  // Serial Monitor.
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== mic example - talk and watch the bar ===");

  // Describe how we want to listen. This struct is a list of settings
  // handed to the audio driver in one go. The short version: receive from
  // a PDM microphone, 16,000 16-bit samples per second, one channel (mono).
  i2s_config_t config = {};
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
  config.sample_rate = SAMPLE_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;  // one mic = mono
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 8;   // the driver collects sound into 8 buffers of
  config.dma_buf_len = 512;   // 512 samples each, in the background, so
                              // nothing is missed while our code is busy

  // Install the driver with those settings.
  if (i2s_driver_install(I2S_NUM_0, &config, 0, nullptr) != ESP_OK) {
    Serial.println("i2s driver install failed");
    while (true) delay(1000);  // sit here forever so the error stays visible
  }

  // Tell the driver which pins the mic is on. (A PDM mic only needs two:
  // a clock we send it, and the data it sends back.)
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = I2S_PIN_NO_CHANGE;
  pins.ws_io_num = MIC_CLK_PIN;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = MIC_DATA_PIN;
  i2s_set_pin(I2S_NUM_0, &pins);

  Serial.println("mic up - a flat bar while you talk means it isn't hearing you");
}

// loop() runs over and over, forever. Each pass: collect a tenth of a
// second of sound, measure how loud it was, draw one bar.
void loop() {
  // Step 1: fill our buffer with fresh samples. i2s_read() hands over
  // whatever sound has arrived so far - it may take a few calls to get the
  // whole tenth of a second, so keep asking until the buffer is full.
  size_t filled = 0;  // how many BYTES we have so far
  while (filled < sizeof(samples)) {
    size_t got = 0;
    if (i2s_read(I2S_NUM_0, (uint8_t *)samples + filled, sizeof(samples) - filled,
                 &got, pdMS_TO_TICKS(500)) != ESP_OK || got == 0) {
      Serial.println("read failed - no data from the mic");
      delay(500);
      return;  // give up on this bar, try again from the top of loop()
    }
    filled += got;
  }

  // Step 2: find the average. This mic's numbers are all shifted a little
  // away from zero (a "DC offset" - a constant lean, like a bathroom scale
  // that reads 2kg with nothing on it). The average IS that lean, so we
  // can subtract it and measure the actual sound.
  const size_t count = sizeof(samples) / sizeof(samples[0]);  // bytes -> number of samples
  int32_t sum = 0;
  for (size_t i = 0; i < count; i++) sum += samples[i];
  int32_t dc = sum / (int32_t)count;

  // Step 3: find the peak - the largest swing away from the average in
  // either direction, which is why negative values are flipped positive.
  int32_t peak = 0;
  for (size_t i = 0; i < count; i++) {
    int32_t v = samples[i] - dc;
    if (v < 0) v = -v;
    if (v > peak) peak = v;
  }

  // Step 4: draw the peak as a bar of # characters, 40 cells wide, where
  // 40 cells = a peak of 4000. Quiet room ~1 cell, speech should hit 10+.
  int cells = peak * 40 / 4000;
  if (cells > 40) cells = 40;  // louder than 4000 still maxes out at 40
  char bar[41];                // 40 characters plus the end-of-text marker
  for (int i = 0; i < 40; i++) bar[i] = i < cells ? '#' : '.';
  bar[40] = '\0';
  Serial.printf("[%s] peak %5ld\n", bar, (long)peak);
}

//-- TRY CHANGING
//--   the 4000 in step 4 -> 1000 makes the bar touchier, 10000 calmer
//--   the buffer size    -> samples[8000] is half a second per bar - slower
//--                         updates, but catches quiet sounds better
//--   make a clap light  -> in step 4: if (peak > 5000) turn an LED on
