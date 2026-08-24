//-- Updated: 2026-08-24 20:40
//----------------------------------------------------------------
//-- CameraDashboard - the camera feed in your browser, over WiFi
//--
//-- The board joins your WiFi and becomes a tiny web server. Open its IP
//-- in a browser and you get a live dashboard: the camera feed refreshing
//-- several times a second, with a status line underneath (frames served,
//-- WiFi signal, uptime). Nothing runs on your PC - the web page itself
//-- is stored in this sketch and served by the board.
//--
//-- This is the first sketch here that uses WiFi. Do CameraCapture first:
//-- it proves the camera alone, so if this one misbehaves you know to
//-- suspect the network half.
//--
//-- HOW IT WORKS
//-- Three ingredients, each a few lines:
//--   1. WiFi.begin() joins your network, exactly like a phone does. The
//--      router hands the board an IP address; we print it to Serial.
//--   2. WebServer listens on port 80 (the normal web port) and lets us
//--      say "when a browser asks for THIS path, run THIS function".
//--      We register three paths:
//--        /       the dashboard page (HTML stored right in this file)
//--        /jpg    take a photo NOW and send it back as a JPEG
//--        /status a one-line report: frames served, signal, uptime
//--   3. The page's little JavaScript loop asks for /jpg over and over.
//--      Each time a picture finishes arriving it immediately asks for the
//--      next one, so the "video" is really a fast slideshow - the board
//--      never pushes anything, the browser just keeps asking.
//--
//-- WIFI SETUP - EDIT TWO LINES
//-- Put your network name and password in the two #defines below. If you
//-- already made src/wifi_config.h for the full OttoFinder, this sketch
//-- finds and uses it automatically and the two lines here are ignored.
//--
//-- WHAT YOU SHOULD SEE (Serial Monitor, 115200 baud)
//--   === camera dashboard ===
//--   camera up
//--   joining "your-network" ....
//--   connected - open http://192.168.1.42 in your browser
//-- then, in the browser on a device ON THE SAME NETWORK, a live picture.
//--
//-- IF IT FAILS
//--   "no PSRAM"           -> Tools > PSRAM > OPI PSRAM, upload again
//--   "camera init failed" -> Sense board / ribbon cable not seated
//--   dots forever         -> wrong SSID or password, or a 5GHz-only
//--                           network - the ESP32 only speaks 2.4GHz
//--   page never loads     -> phone/PC on a different network (guest WiFi
//--                           and hotspots count as different), or the
//--                           router isolates its clients from each other
//----------------------------------------------------------------
#include <Arduino.h>
#include <WiFi.h>        // joins the network
#include <WebServer.h>   // answers the browser
#include "esp_camera.h"  // the camera driver
#include "camera_pins.h" // which chip pin each camera wire is on (from this library)

// Use the shared config file when it exists, otherwise the two lines below.
#if __has_include("wifi_config.h")
#include "wifi_config.h"
#else
#define WIFI_SSID "your-network-name"
#define WIFI_PASS "your-network-password"
#endif

WebServer web(80);            // the server, on the standard web port
uint32_t framesServed = 0;    // counts photos sent, for the status line

//----------------------------------------------------------------
//-- The dashboard page. One page of HTML and JavaScript, stored in the
//-- chip's flash as a big string and handed to any browser that asks for /.
//-- The R"rawliteral(...)" wrapper just means "take all of this literally,
//-- quotes and newlines included".
//--
//-- The JavaScript at the bottom is the engine: load /jpg into the <img>,
//-- and the moment it finishes ("onload"), ask for the next one. The
//-- "?t=" + Date.now() makes every request look different so the browser
//-- fetches a fresh photo instead of showing you its cached copy.
//----------------------------------------------------------------
static const char PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Otto camera</title>
<style>
  body { background:#111; color:#ddd; font-family:sans-serif;
         text-align:center; margin:0; padding:1rem; }
  img  { max-width:100%; border-radius:8px; background:#000; }
  #bar { color:#8c8; font-size:0.9rem; margin-top:0.5rem; }
</style></head><body>
<h2>Otto camera</h2>
<img id="cam" alt="waiting for first frame...">
<div id="bar">connecting...</div>
<script>
  const img = document.getElementById('cam');
  const bar = document.getElementById('bar');
  let frames = 0;

  // The refresh loop: when a frame lands, immediately ask for the next.
  // If one fails (WiFi hiccup), wait a second and try again.
  img.onload  = () => { frames++; next(); };
  img.onerror = () => setTimeout(next, 1000);
  function next() { img.src = '/jpg?t=' + Date.now(); }
  next();

  // Once a second: show our frame rate and ask the board how it's doing.
  let last = 0;
  setInterval(async () => {
    let line = (frames - last) + ' fps';
    last = frames;
    try {
      const r = await fetch('/status');
      line += ' - ' + await r.text();
    } catch (e) { line += ' - status unreachable'; }
    bar.textContent = line;
  }, 1000);
</script></body></html>
)rawliteral";

// Browser asked for "/" - send the page above.
void handleRoot() {
  web.send_P(200, "text/html", PAGE);
}

// Browser asked for "/jpg" - take a photo right now and send it back.
void handleJpg() {
  camera_fb_t *fb = esp_camera_fb_get();  // borrow a frame from the driver
  if (!fb) {
    web.send(503, "text/plain", "capture failed");
    return;
  }
  // Send the headers ourselves (setContentLength + an empty body), then
  // write the JPEG bytes straight down the connection. write() may take
  // fewer bytes than offered when the network is busy, so loop until done.
  web.setContentLength(fb->len);
  web.send(200, "image/jpeg", "");
  WiFiClient client = web.client();
  size_t sent = 0;
  while (sent < fb->len && client.connected()) {
    sent += client.write(fb->buf + sent, fb->len - sent);
  }
  esp_camera_fb_return(fb);  // ALWAYS give the frame back - see CameraCapture
  framesServed++;
}

// Browser asked for "/status" - a plain-text line for the dashboard's bar.
void handleStatus() {
  char line[96];
  snprintf(line, sizeof(line), "%lu frames served - WiFi %d dBm - up %lus",
           (unsigned long)framesServed, WiFi.RSSI(),
           (unsigned long)(millis() / 1000));
  web.send(200, "text/plain", line);
}

void setup() {
  Serial.begin(115200);
  delay(2000);  // the USB link needs a moment before prints get through
  Serial.println("=== camera dashboard ===");

  // -- Camera, exactly as in CameraCapture (see that sketch for the tour) --
  if (!psramFound()) {
    Serial.println("no PSRAM - set Tools > PSRAM > OPI PSRAM and re-upload");
    while (true) delay(1000);
  }
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_SVGA;      // 800x600 - try QVGA for more fps
  config.jpeg_quality = 12;                // 0-63, LOWER = better quality
  config.fb_count = 2;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.grab_mode = CAMERA_GRAB_LATEST;   // browsers always get the NEWEST
                                           // frame, never a stale queued one
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("camera init failed: 0x%x - is the Sense board seated?\n", err);
    while (true) delay(1000);
  }

  // The sensor's auto-exposure needs a few frames to settle, so the first
  // pictures come out dark. Take and discard a few now, before anyone looks.
  for (int i = 0; i < 4; i++) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
  }
  Serial.println("camera up");

  // -- WiFi --
  WiFi.mode(WIFI_STA);           // STAtion = join a network (vs make one)
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("joining \"%s\" ", WIFI_SSID);
  while (WiFi.status() != WL_CONNECTED) {
    Serial.print(".");           // one dot per half-second of waiting
    delay(500);
  }
  // By default the WiFi radio naps between packets to save power. Naps add
  // lag to every single request, which a live feed feels badly - stay awake.
  WiFi.setSleep(false);
  Serial.printf("\nconnected - open http://%s in your browser\n",
                WiFi.localIP().toString().c_str());

  // -- Web server: which function answers which path --
  web.on("/", handleRoot);
  web.on("/jpg", handleJpg);
  web.on("/status", handleStatus);
  web.begin();
}

// loop() just keeps the server answering. handleClient() checks "has any
// browser asked for something?" and runs the matching handler if so. It
// must be called often - every delay() elsewhere would freeze the feed.
void loop() {
  web.handleClient();
}

//-- TRY CHANGING
//--   frame_size    -> FRAMESIZE_QVGA (320x240): smaller photos move faster,
//--                    watch the fps counter roughly double
//--   jpeg_quality  -> 4 for finer detail - and see what it costs in fps
//--   the HTML      -> restyle the page, add a title, change the colours;
//--                    the board serves whatever you put in PAGE
//--   two browsers  -> open the page on your phone AND your PC. Both work -
//--                    and each roughly halves the other's frame rate,
//--                    because the board serves them one photo at a time
