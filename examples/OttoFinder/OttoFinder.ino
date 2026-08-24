//-- Updated: 2026-08-24 22:58
//----------------------------------------------------------------
//-- Object finder - the complete robot
//-- The complete loop. Record 3s of audio, capture a frame, POST both. One
//-- model call transcribes what you asked for and locates it. Then, if you
//-- ask it to hunt, Otto sweeps the room until he sees the thing and walks at
//-- it.
//--
//--   File > Examples > OttoFinder > OttoFinder, Upload, monitor at 115200
//--
//-- Serial: Enter records and searches by voice. Type an object name to skip
//-- the mic and search by text. Commands start with '/' - /hunt, /stop, /home
//-- and the rest, listed at boot.
//-- Browser: open the board's IP for a live view, both search buttons, the
//-- hunt controls, manual driving, the returned box drawn over the exact frame
//-- that was analysed, and playback of what it heard.
//-- Ears: while idle the board listens by itself. A simple RMS gate watches
//-- the mic; when speech trips it, the phrase is recorded (with a pre-roll so
//-- the first word survives) and sent with a frame to /command, where one
//-- model call transcribes it and names the intent - find, hunt, dance or
//-- stop. /ears toggles it, /vad tunes the gate.
//-- LCD: a pair of eyes on the left, looking wherever the object turned out to
//-- be, with the object name on the top line and what he's doing underneath.
//-- It also carries the boot status and the board's IP, so you don't need a
//-- serial cable to use it. See face.h for how the eyes are drawn.
//--
//-- The spec calls for the ESP_I2S library, but that ships with ESP32 core
//-- 3.x and this project is on 2.0.17. The legacy IDF driver does PDM RX on
//-- the S3 just fine, so we drive it directly rather than churn the toolchain.
//----------------------------------------------------------------
#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESP32Servo.h>
#include <HTTPClient.h>
#include <LiquidCrystal_PCF8574.h>
#include <Otto.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>

#include "camera_pins.h"
#include "driver/i2s.h"
#include "esp_camera.h"
#include "esp_wifi.h"
#include "face.h"
#include "wifi_config.h"

#ifndef SERVER_HOST
#define SERVER_HOST "192.168.1.128"
#endif
#ifndef SERVER_PORT
#define SERVER_PORT 8000
#endif

// The OpenRouter round trip is 2-5s, sometimes more. Allow plenty.
#define HTTP_TIMEOUT_MS 30000

// Sense expansion board PDM mic. Clock out on 42, data in on 41. On the S3 the
// camera runs on LCD_CAM rather than I2S, so I2S0 is ours and the two coexist.
#define MIC_CLK_PIN  42
#define MIC_DATA_PIN 41

#define SAMPLE_RATE     16000
#define RECORD_SECONDS  3
#define WAV_HEADER_SIZE 44

// Hands-free listening. While idle the mic stays live and loop() reads it one
// chunk at a time; a chunk is 32ms, and the gate only arms after EARS_HOT
// chunks in a row over the threshold, so a door click doesn't trigger it and
// a word does. The ring keeps the chunks that tripped the gate, so the clip
// that gets sent starts just before the first word rather than just after it.
#define EARS_CHUNK   512   // samples per gate chunk - 32ms at 16kHz
#define EARS_RING    8     // pre-roll chunks kept, 256ms
#define EARS_HOT     3     // consecutive loud chunks before it counts as speech
#define EARS_MUTE_MS 1200  // deaf spell after our own speaker, or it hears itself

// 16x2 HD44780 with I2C built in (4 side pins), pads D4/D5. VCC must be 5V -
// this module shows nothing at 3V3 or on a 3.7V cell, and has no contrast
// pot. See the LcdHello README for the pull-up caveat that comes with 5V.
#define LCD_SDA  5
#define LCD_SCL  6
#define LCD_COLS 16
#define LCD_ROWS 2

// Otto's legs on D0-D3, right side first, with the LCD on the two pads above
// them. No buzzer and no ultrasonic sensor are wired, which is what makes the
// one-board answer fit: four servos, two I2C lines, three for the speaker, and
// D6 and D7 still spare.
//   D0 GPIO1 right leg    D1 GPIO2 right foot
//   D3 GPIO4 left leg     D2 GPIO3 left foot
#define LEG_RIGHT_LEG  1
#define LEG_RIGHT_FOOT 2
#define LEG_LEFT_FOOT  3
#define LEG_LEFT_LEG   4

// Gait period, ms per cycle. Loaded from NVS in setupLegs() with the rest of
// the gait tunables - legs_test.cpp is where all of them get tuned.
int gaitPeriodMs = 1000;

// Turn bias per direction - the weak-side hip amplitude, smaller = sharper.
// This body turns right better than left, so the sides tune apart: /turn
// writes these, and they override legs_test's single saved value once set.
int turnBiasLeft = 10;
int turnBiasRight = 10;

// Speaker - ES7148 I2S DAC into a PAM8403, on I2S1. The mic has I2S0 and the
// two are separate driver instances, so they coexist the same way the camera
// and the LCD do.
//
// SCK goes to ground, not to a pad. A driven master clock also works but is
// audibly crackly - 4.096MHz isn't an integer division of the 160MHz root, so
// without APLL the driver approximates it and the DAC locks onto the jitter.
// Its own PLL off BCK does better. See spk_test.cpp.
#define SPK_BCLK 7  // D8
#define SPK_LRCK 8  // D9
#define SPK_DOUT 9  // D10

// SAPI hands back speech that peaks near full scale, which is louder than this
// speaker wants off USB power. 0.4 is the level the bring-up test settled on.
#define SPK_GAIN 0.4f

// DMA depth, named because setup and the drain at the end of a phrase have to
// agree on it. 8 x 256 frames at 16kHz is 128ms of audio in flight.
#define SPK_DMA_BUFS 8
#define SPK_DMA_LEN  256
#define SPK_DMA_MS   (1000 * SPK_DMA_BUFS * SPK_DMA_LEN / SAMPLE_RATE)

// 16s of speech. Nothing Otto says comes close; this is here so a confused
// server can't talk us into an unbounded allocation.
#define SAY_MAX_BYTES (512 * 1024)

// Otto's gait is a rock, not a glide. Let the body stop swaying before the
// next frame. The exposure warm-up frames run inside this window, not after
// it - see huntStep(). Loaded from NVS with the gait tunables in setupLegs();
// 450 was set generously, so trim it live with /settle and it sticks.
int settleMs = 450;

// One name is enough - there's one robot. The server holds the object and the
// turn count against it.
#define HUNT_SESSION "otto"

// 3s of 16-bit mono at 16kHz. ~96KB, nothing in an 8MB PSRAM.
static const size_t SAMPLE_COUNT = SAMPLE_RATE * RECORD_SECONDS;
static const size_t PCM_BYTES = SAMPLE_COUNT * sizeof(int16_t);
static const size_t WAV_BYTES = WAV_HEADER_SIZE + PCM_BYTES;

WebServer web(80);
String target = "coffee mug";
bool cameraReady = false;
bool micReady = false;

// PDM mics sit well below full scale at speaking distance. Gain is applied on
// the board so the WAV we upload is already loud enough to transcribe.
int micGain = 8;

// Hands-free listening state. earsOn is the user's switch; earsRunning says
// the mic is actually clocking right now - it stops for recordings, for the
// mute window and while a hunt owns the loop. The threshold is a gained RMS,
// the same number printMicStats() reports, so /vad can be tuned against it.
bool earsOn = true;
bool earsRunning = false;
uint32_t earsMuteUntil = 0;
int earsDiscard = 0;      // chunks to bin after a start - the startup thump
int vadThreshold = 1000;  // gained RMS a chunk must beat; /vad tunes it, NVS keeps it
int vadHot = 0;           // consecutive chunks over the threshold so far
int vadLevel = 0;         // last chunk's gained RMS, for /vad's readout
static int16_t earsRing[EARS_RING][EARS_CHUNK];
int earsRingAt = 0;      // next slot to write
int earsRingFilled = 0;  // slots holding real audio

// Header and PCM in one block, so a finished recording is POST-ready as it
// stands.
uint8_t *wavBuffer = nullptr;
bool haveClip = false;

// The frame that was actually sent, kept so the browser can draw the box over
// the right picture instead of a fresh capture that no longer matches.
uint8_t *lastFrame = nullptr;
size_t lastFrameLen = 0;
String lastResult = "";

// Optional output. The finder works fine without a display, so a missing LCD
// is a warning rather than a failure.
LiquidCrystal_PCF8574 *lcd = nullptr;

// Also optional, and quieter about it than the LCD - there's no way to tell a
// missing speaker from a working one in software. If I2S1 comes up, we assume
// something is listening.
bool speakerReady = false;

// Face state. faceOnScreen says the eyes are up, so they're allowed to blink;
// idleFace says nothing is happening either, so they can also wander. Every
// screen sets both, which is why nothing else has to remember to turn the
// animation off before it prints.
bool faceOnScreen = false;
bool idleFace = false;
bool bootDone = false;  // nothing animates until there's an IP to animate with
uint32_t screenSince = 0;
uint32_t idleNextBlink = 0;

// A blink is a 140ms pause in loop(), so it stays well clear of anything that
// has to feel responsive. A text screen holds for half a minute - long enough
// to note the IP or read a failure twice - and then the eyes take over.
#define IDLE_BLINK_MS   5000
#define SCREEN_HOLD_MS 30000

// The legs. Also optional - without them the board can still listen, look and
// answer, it just can't go looking.
Otto bot;
Preferences prefs;
bool legsReady = false;

// A hunt runs a step at a time out of loop(), not inside a web handler. Each
// step blocks for the model round trip and then for the walking, which is
// seconds; running it from the handler would mean no way to press stop.
bool huntActive = false;
bool huntVoice = false;    // record on the first step, then search on text
bool huntReset = false;    // tell the server to start the session over
bool huntWarmed = false;   // exposure warm-up already done, in the settle window
uint32_t huntNextMs = 0;   // don't capture until the body has stopped swaying
int huntSteps = 0;
String huntAction = "";

// A rolling log the browser can read, so the board is debuggable with no serial
// cable attached. Anything worth seeing goes through logLine(), which writes to
// both. Sized to cover a whole search plus the boot sequence before it.
#define LOG_LINES    48
#define LOG_LINE_LEN 96
static char logRing[LOG_LINES][LOG_LINE_LEN];
static uint32_t logCount = 0;  // lines ever written, not the ring index

struct MicStats {
  int32_t dc;
  int16_t peak;
  int16_t rms;
  uint32_t clipped;
  uint32_t elapsedMs;
} lastMic = {};

void logLine(const char *fmt, ...);
void setupCamera();
void setupMic();
void setupSpeaker();
void spkBeep(float hz, uint32_t ms);
void say(const String &text);
void setupLcd();
void lcdReinit();
void setupLegs();
void setupWiFi();
bool checkServer();
bool record();
void printMicStats();
void lcdShow(const char *top, const char *bottom);
void lcdFace(face::Gaze gaze);
void lcdIdle();
static void idleTick();  // defined below lcdIdle(), called from loop() above it
int postFrame(const char *path, bool useVoice, const String &object,
              const char *session, bool reset, bool warmup = true);
void runSearch(bool useVoice, const String &object);
void huntStart(bool useVoice, const String &object);
void huntStop(const char *why);
void huntStep();
bool doMove(const String &action);
void doDance();
void earsStart();
void earsStop();
void earsTick();
void earsCommand();
void serialCommand(const String &cmd);
void handleRoot();
void handleJpg();
void handleLast();
void handleLastWav();
void handleLog();
void handleStatus();
void handleFind();
void handleListen();
void handleHunt();
void handleStop();
void handleMove();
void handleEars();
void handleSpeak();

const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Object finder</title>
<style>
body{font-family:Arial,sans-serif;background:#1a1a2e;color:#eee;padding:10px;max-width:860px;margin:0 auto}
h1{color:#e94560;margin:8px 0;font-size:20px;text-align:center}
/* Phone-first: controls stack on top, the camera sits under them at a size
that leaves the buttons in thumb reach. On anything desktop-width the two
become side-by-side columns - camera left, controls right - with the camera
stuck to the top of the viewport so it stays visible while the log scrolls. */
#cols{display:flex;flex-direction:column}
#cam{order:1;width:min(65%,340px);margin:0 auto}
#panel{order:0;min-width:0}
@media(min-width:700px){
body{max-width:1200px}
#cols{flex-direction:row;align-items:flex-start;gap:14px;}
#cam{order:0;width:42%;margin:0;position:sticky;top:10px}
#panel{order:1;flex:1}
}
/* The camera is mounted on its side, so the frame is shown given a quarter
turn anticlockwise, matching the turn the server gives it before analysis -
which is why the box coordinates land correctly on this rotated view. The wrap
is portrait (the 4:3 frame turned), and the img is laid out at 4/3 the wrap's
width so that once rotated it fills the wrap exactly. */
#wrap{position:relative;aspect-ratio:3/4;overflow:hidden;border-radius:8px;background:#16213e}
img{position:absolute;top:50%;left:50%;width:133.333%;transform:translate(-50%,-50%) rotate(-90deg)}
#box{position:absolute;border:3px solid #e94560;border-radius:2px;display:none}
#tag{position:absolute;top:-22px;left:-3px;background:#e94560;color:#fff;font-size:12px;font-weight:bold;padding:2px 6px;border-radius:4px;white-space:nowrap;line-height:1.4}
.row{display:flex;gap:6px;margin:8px 0}
input{flex:1;padding:12px;border:none;border-radius:8px;font-size:15px;background:#16213e;color:#eee}
button{background:#0f3460;color:#fff;border:none;border-radius:8px;padding:12px 18px;font-size:15px;font-weight:bold}
button:hover{cursor:pointer}
button:active{color:#000}
.drive{background:#533483;font-size:13px;padding:10px 8px}
#halt{background:#c70039}
button:disabled{opacity:.5}
/* Arrow-pad for driving: forward/back/turns around a Stop in the middle,
which also halts a hunt the ears kicked off. */
#pad{display:grid;grid-template-columns:repeat(3,1fr);grid-template-areas:". fw ." "tl st tr" ". bw .";gap:6px;margin:8px auto;max-width:340px}
#hunt,#out{font-family:monospace;font-size:13px;background:#16213e;border-radius:8px;padding:10px}
#hunt{margin:8px 0;color:#8fd9b0;display:none}
#out{white-space:pre-wrap;min-height:40px}
.hdr{display:flex;justify-content:space-between;align-items:center;margin:10px 0 4px}
.hdr span{color:#e94560;font-size:13px;font-weight:bold}
.hdr label{font-size:12px;color:#9aa;margin-right:8px;font-weight:normal}
.hdr button{font-size:12px;padding:5px 12px}
#log{font-family:monospace;font-size:11px;line-height:1.45;background:#0d1117;border-radius:8px;padding:8px;white-space:pre;overflow:auto;max-height:230px;color:#9fb0c0;display:none}
</style>
</head>
<body>
<h1>OBJECT FINDER</h1>
<div id="cols">
<div id="cam">
<div id="wrap"><img id="shot" src="/jpg"><div id="box"><div id="tag"></div></div></div>
</div>
<div id="panel">
<div class="row">
<input id="obj" value="coffee mug" placeholder="what to look for">
<button id="go" onclick="find()">Find</button>
</div>
<div id="hunt"></div>
<div id="pad">
<button class="drive" style="grid-area:fw" onclick="drive('fw')">Forward</button>
<button class="drive" style="grid-area:tl" onclick="drive('tl')">&lt; Turn</button>
<button id="halt" style="grid-area:st" onclick="halt()">Stop</button>
<button class="drive" style="grid-area:tr" onclick="drive('tr')">Turn &gt;</button>
<button class="drive" style="grid-area:bw" onclick="drive('bw')">Back</button>
</div>
<div class="row">
<button onclick="live()">Refresh</button>
<button id="autobtn" onclick="toggle()">Live: off</button>
<button id="earsbtn" onclick="ears()">Ears: ?</button>
<button onclick="clearBox()">Clear box</button>
<button onclick="speak()">Say hello</button>
<button class="drive" onclick="drive('relax')">Relax legs</button>
</div>
<div id="out">ready</div>
<div class="hdr">
<span>BOARD LOG</span>
<span>
<label id="followlab" style="display:none"><input type="checkbox" id="follow" checked> follow</label>
<button id="logbtn" onclick="toggleLog()">Show</button>
</span>
</div>
<pre id="log">loading...</pre>
</div>
</div>
<script>
let timer=null, logTimer=null, wasHunting=false, liveOn=false, logOn=false;
// Breathing room between frames, so the log and status polls get a turn on the
// board's single thread instead of queueing behind a solid wall of JPEGs.
const LIVE_GAP_MS=500;
// The box stays put across live refreshes - it's where the object was in the
// last analysed frame, so it only lies once you move the camera.
//
// One frame at a time, chained off onload rather than fired on a fixed
// interval. An XGA frame is ~60-80KB and the board's web server is single
// threaded, sharing itself with the /log and /status polls, so a frame can
// easily take longer than a fixed interval would allow. Setting src again
// while one is still loading makes the browser abort the transfer, which the
// board sees as write() failing with ECONNRESET - a storm of them on the
// serial log and a picture that never updates. Chaining paces the refresh to
// whatever the board can actually manage.
function live(){
  const img=document.getElementById('shot');
  img.onload=img.onerror=function(){
    img.onload=img.onerror=null;
    if(liveOn)timer=setTimeout(live,LIVE_GAP_MS);
  };
  img.src='/jpg?t='+Date.now();
}
function clearBox(){
  document.getElementById('box').style.display='none';
}
function toggle(){
  const b=document.getElementById('autobtn');
  if(liveOn){
    liveOn=false;
    if(timer){clearTimeout(timer);timer=null;}
    b.textContent='Live: off';
  }else{
    liveOn=true;
    b.textContent='Live: on';
    live();
  }
}
function find(){
  const obj=document.getElementById('obj').value.trim();
  if(!obj)return;
  run('/find?object='+encodeURIComponent(obj),'searching for "'+obj+'"...');
}
async function halt(){
  try{await fetch('/stop');}catch(e){}
  pullStatus();
}
async function drive(a){
  try{await fetch('/move?a='+a);}catch(e){}
}
// Speaker test. The board fetches the phrase from the server and plays it,
// blocking its single thread for the duration - a couple of seconds of
// silence from the other buttons while it talks is normal.
async function speak(){
  const out=document.getElementById('out');
  out.textContent='saying hello...';
  try{
    const r=await fetch('/speak');
    const d=await r.json();
    out.textContent=d.ok?'said hello':('speaker: '+(d.detail||'failed'));
  }catch(e){
    out.textContent='request failed: '+e;
  }
}
// Hands-free listening. The board answers with its status, which names the
// state it actually ended up in - the label follows that, not a guess.
function setEars(on){
  document.getElementById('earsbtn').textContent='Ears: '+(on?'on':'off');
}
async function ears(){
  try{
    const d=await (await fetch('/ears')).json();
    setEars(d.ears);
  }catch(e){}
}
// Hidden by default - each poll is one more request on the board's single
// threaded server, so the log is only fetched while someone's looking at it.
function toggleLog(){
  logOn=!logOn;
  document.getElementById('log').style.display=logOn?'block':'none';
  document.getElementById('followlab').style.display=logOn?'inline':'none';
  document.getElementById('logbtn').textContent=logOn?'Hide':'Show';
  if(logOn)pullLog();
}
// The board can't serve the log while a search is blocking it, so the poll
// pauses for the duration and catches up in one go afterwards.
async function pullLog(){
  if(!logOn)return;
  try{
    const t=await (await fetch('/log')).text();
    const el=document.getElementById('log');
    el.textContent=t;
    if(document.getElementById('follow').checked)el.scrollTop=el.scrollHeight;
  }catch(e){}
}
// While a hunt is running the board is busy walking or waiting on the model,
// so these come back in bursts between steps rather than on the beat.
async function pullStatus(){
  try{
    const d=await (await fetch('/status')).json();
    if(typeof d.ears!=='undefined')setEars(d.ears);
    const el=document.getElementById('hunt');
    if(!d.hunting&&!d.action){el.style.display='none';wasHunting=false;return;}
    el.style.display='block';
    el.textContent=(d.hunting?'HUNTING ':'stopped after ')+'"'+d.object+'"  step '+d.steps+
      (d.action?'\nlast action: '+d.action:'');
    // A finished hunt should show its own last frame, not a stale one - but
    // only on the poll where it actually finishes, and not over a running live
    // feed. The board keeps reporting the last action until the next hunt
    // starts, so doing this on every poll would drag the image back to
    // /last.jpg every 2s, aborting whatever frame was mid-flight.
    if(wasHunting&&!d.hunting&&!liveOn)document.getElementById('shot').src='/last.jpg?t='+Date.now();
    wasHunting=d.hunting;
  }catch(e){}
}
async function run(url,msg){
  const out=document.getElementById('out');
  const btns=document.querySelectorAll('button');
  // One request at a time - the board's web server is single threaded and the
  // POST blocks it, so a live refresh mid-search would just stall.
  const wasLive=liveOn;
  if(wasLive)toggle();
  clearInterval(logTimer);
  btns.forEach(b=>b.disabled=true);
  out.textContent=msg;
  try{
    const r=await fetch(url);
    const d=await r.json();
    // Show the frame that was analysed, not a new one.
    document.getElementById('shot').src='/last.jpg?t='+Date.now();
    if(d.object)document.getElementById('obj').value=d.object;
    if(d.found&&d.pixels&&d.frame_size){
      const [fw,fh]=d.frame_size, p=d.pixels, b=document.getElementById('box');
      b.style.left=(p.xmin/fw*100)+'%';
      b.style.top=(p.ymin/fh*100)+'%';
      b.style.width=((p.xmax-p.xmin)/fw*100)+'%';
      b.style.height=((p.ymax-p.ymin)/fh*100)+'%';
      b.style.display='block';
      document.getElementById('tag').textContent=d.object+' ('+(d.confidence||'?')+')';
      out.textContent=d.object+' -> '+d.zone+'\nconfidence: '+(d.confidence||'unknown')+'\n'+d.latency_ms+'ms';
    }else{
      clearBox();
      out.textContent='no '+(d.object||'match')+' in this frame'+(d.detail?'\n'+d.detail:'');
    }
  }catch(e){
    out.textContent='request failed: '+e;
  }
  btns.forEach(b=>b.disabled=false);
  await pullLog();  // everything the search logged, in one catch-up
  logTimer=setInterval(poll,2000);
  if(wasLive)toggle();  // back to the live feed, box still drawn
}
function poll(){pullLog();pullStatus();}
poll();
logTimer=setInterval(poll,2000);
</script>
</body>
</html>
)rawliteral";

void setup() {
  Serial.begin(115200);
  uint32_t waited = millis();
  while (!Serial && millis() - waited < 3000) delay(50);
  delay(500);

  Serial.println("\n================================");
  logLine("OBJECT FINDER");
  Serial.println("================================");
  logLine("[PSRAM] found=%s size=%u bytes", psramFound() ? "yes" : "NO",
          (unsigned)ESP.getPsramSize());

  // Display before anything that can fail, so a failure has somewhere to show
  // itself. It's on I2C pads D4/D5 and shares nothing with the expansion
  // board, so it doesn't disturb the camera-before-mic order below.
  setupLcd();
  lcdShow("Object finder", "starting up...");

  // Camera before the mic. The two share the expansion board and the camera is
  // fussier about init order.
  setupCamera();
  if (!cameraReady) {
    logLine("[FAIL] camera did not init - check the expansion board");
    lcdShow("camera failed", "check the board");
    return;
  }

  // 96KB won't fit comfortably in DRAM alongside WiFi, so PSRAM or nothing.
  wavBuffer = (uint8_t *)ps_malloc(WAV_BYTES);
  if (wavBuffer) {
    logLine("[BUF]  %u bytes at %p", (unsigned)WAV_BYTES, wavBuffer);
    setupMic();
  } else {
    logLine("[FAIL] could not allocate %u bytes for audio - is PSRAM enabled?",
            (unsigned)WAV_BYTES);
  }

  // A dead mic isn't fatal. Text search still works, so carry on and say so.
  if (!micReady)
    logLine("[WARN] no mic - voice search off, type object names instead");

  // After the camera. setupLegs() has to know the camera already owns its LEDC
  // timer before it lets the servo library pick one.
  setupLegs();

  // The speaker is on I2S1 and the mic on I2S0, so order between them doesn't
  // matter. It goes after the legs only because Otto.init() calls pinMode() on
  // its buzzer pin, and it's worth having that happen before anything that
  // might one day share a pad with it.
  setupSpeaker();

  // Two short notes, generated on the board. No server, no network, so if these
  // sound the audio hardware is good and anything silent afterwards is the
  // /say round trip rather than the DAC.
  if (speakerReady) {
    spkBeep(660, 90);
    spkBeep(880, 110);
  }

  lcdShow("connecting to", WIFI_SSID);
  setupWiFi();
  if (WiFi.status() != WL_CONNECTED) {
    logLine("[FAIL] no WiFi - can't reach the server");
    lcdShow("no wifi", WIFI_SSID);
    return;
  }

  checkServer();

  web.on("/", handleRoot);
  web.on("/jpg", handleJpg);
  web.on("/last.jpg", handleLast);
  web.on("/last.wav", handleLastWav);
  web.on("/log", handleLog);
  web.on("/status", handleStatus);
  web.on("/find", handleFind);
  web.on("/listen", handleListen);
  web.on("/hunt", handleHunt);
  web.on("/stop", handleStop);
  web.on("/move", handleMove);
  web.on("/ears", handleEars);
  web.on("/speak", handleSpeak);
  web.onNotFound([]() {
    // Browsers ask for /favicon.ico unprompted, which otherwise fills the log
    // with handler-not-found errors. Answer quietly, but name the path so a
    // genuinely missing route still stands out.
    logLine("[WEB] 404 %s", web.uri().c_str());
    web.send(404, "text/plain", "not found");
  });
  web.begin();
  logLine("[WEB]  open http://%s", WiFi.localIP().toString().c_str());

  // The IP first, since that's what you want the moment it boots - it's how
  // you reach the dashboard, where the words live now. After the usual screen
  // hold the idle eyes take over for good; the IP stays in the log.
  lcdShow("ready to search", WiFi.localIP().toString().c_str());
  bootDone = true;

  if (earsOn && micReady)
    logLine("[EARS] hands-free on - say \"find me a ...\" (hunts), \"where is the ...\" or \"do a dance\"");

  Serial.println("\n[READY] Enter     record 3s and search by voice");
  Serial.printf("[READY] <name>    search by text instead (now '%s')\n",
                target.c_str());
  Serial.printf("[READY] + or -    mic gain (now %dx)\n", micGain);
  Serial.println("[READY] /hunt     ask out loud, then go and find it");
  Serial.println("[READY] /hunt X   go and find an X");
  Serial.println("[READY] /stop     stop hunting, stand still");
  Serial.println("[READY] /say X    say X out loud (bare /say tries a phrase)");
  Serial.printf("[READY] /ears     hands-free listening on/off (now %s)\n",
                earsOn ? "on" : "off");
  Serial.printf("[READY] /vad N    speech gate level (now %d) - bare /vad reads it back\n",
                vadThreshold);
  Serial.println("[READY] /dance    do a little dance");
  Serial.printf("[READY] /settle N wait N ms after a move before the frame (now %d)\n",
                settleMs);
  Serial.printf("[READY] /turn L R  turn bias per side, smaller = sharper (now L%d/R%d)\n",
                turnBiasLeft, turnBiasRight);
  Serial.println("[READY] /home /fw /bw /tl /tr /relax   drive by hand");
}

void loop() {
  web.handleClient();

  if (Serial.available() > 0) {
    String line = Serial.readStringUntil('\n');
    line.trim();

    if (line == "+" || line == "-") {
      if (line == "+" && micGain < 64) micGain *= 2;
      if (line == "-" && micGain > 1) micGain /= 2;
      logLine("[MIC] gain %dx", micGain);
      return;
    }

    if (line.startsWith("/")) {
      serialCommand(line);
      return;
    }

    if (!cameraReady || WiFi.status() != WL_CONNECTED) {
      logLine("[SKIP] camera or WiFi not ready");
      return;
    }

    // Typing while hunting means you've changed your mind. Stop first, then do
    // what was asked - two searches at once would fight over the camera.
    if (huntActive) huntStop("interrupted");

    // A bare Enter is the product loop: talk to it. A typed name is the text
    // fallback, which the hunt sweeps on.
    if (line.length() == 0) {
      runSearch(true, String());
    } else {
      target = line;
      runSearch(false, target);
    }
    return;
  }

  // One step per pass, and only once the body has stopped moving. Everything
  // in a step blocks, so this is where the seconds go - but web.handleClient()
  // gets a look in between steps, which is what makes Stop work.
  if (huntActive && (int32_t)(millis() - huntNextMs) >= 0) {
    huntStep();
    return;
  }

  // Nothing else to do, so listen, then blink. Not during a hunt, though: this
  // also runs in the settle window between steps, where the mic would hear the
  // servos and the eyes are busy saying which way he's about to turn.
  if (!huntActive) {
    earsTick();
    idleTick();

    // The LCD is on the servo pack, which has its own switch. If it came on
    // after the board, boot scanned an empty bus - keep looking rather than
    // insisting the switches go on in the right order. A probe of an absent
    // address is two I2C ops, nothing worth rationing harder than this.
    static uint32_t lcdRetryAt = 0;
    if (!lcd && (int32_t)(millis() - lcdRetryAt) >= 0) {
      lcdRetryAt = millis() + 5000;
      setupLcd();
      if (lcd && bootDone)
        lcdShow("found you!", WiFi.localIP().toString().c_str());
    }
  }

  delay(10);
}

// Serial commands, '/' prefixed so they can't be mistaken for an object name.
void serialCommand(const String &cmd) {
  if (cmd.startsWith("/hunt")) {
    String what = cmd.substring(5);
    what.trim();
    if (what.length()) {
      target = what;
      huntStart(false, target);
    } else {
      huntStart(true, String());
    }
    return;
  }
  if (cmd == "/stop") {
    huntStop("asked to stop");
    return;
  }
  if (cmd.startsWith("/say")) {
    String what = cmd.substring(4);
    what.trim();
    if (!speakerReady) {
      logLine("[SPK] not initialised - nothing to say it with");
    } else {
      say(what.length() ? what : String("Found it!"));
    }
    return;
  }
  if (cmd == "/ears") {
    earsOn = !earsOn;
    if (!earsOn) earsStop();
    logLine("[EARS] %s", earsOn ? "on - listening for commands" : "off");
    return;
  }
  if (cmd.startsWith("/vad")) {
    String value = cmd.substring(4);
    value.trim();
    if (value.length()) {
      vadThreshold = constrain(value.toInt(), 100, 20000);
      prefs.begin("otto-cal", false);
      prefs.putInt("VT", vadThreshold);
      prefs.end();
    }
    logLine("[EARS] gate %d, last chunk %d - talk, watch the level, set it between",
            vadThreshold, vadLevel);
    return;
  }
  if (cmd == "/dance") {
    doDance();
    return;
  }
  if (cmd.startsWith("/settle")) {
    String value = cmd.substring(7);
    value.trim();
    if (value.length()) {
      settleMs = constrain(value.toInt(), 0, 2000);
      prefs.begin("otto-cal", false);
      prefs.putInt("ST", settleMs);
      prefs.end();
    }
    logLine("[HUNT] settle %dms - drop it until the boxes get worse", settleMs);
    return;
  }
  // "/turn 4 10": left bias 4, right bias 10. One number sets both. Checked
  // before the drive commands, but /tl and /tr don't collide with the prefix.
  if (cmd.startsWith("/turn")) {
    String value = cmd.substring(5);
    value.trim();
    if (value.length()) {
      int sp = value.indexOf(' ');
      turnBiasLeft = constrain(value.toInt(), 0, 45);
      turnBiasRight = sp > 0
                          ? constrain(value.substring(sp + 1).toInt(), 0, 45)
                          : turnBiasLeft;
      bot.setTurnBias(turnBiasLeft, turnBiasRight);
      prefs.begin("otto-cal", false);
      prefs.putInt("GWL", turnBiasLeft);
      prefs.putInt("GWR", turnBiasRight);
      prefs.end();
    }
    logLine("[LEGS] turn bias L%d/R%d - smaller is sharper, 0 pivots",
            turnBiasLeft, turnBiasRight);
    return;
  }

  if (!legsReady) {
    logLine("[LEGS] not initialised - nothing to drive");
    return;
  }
  if (huntActive) huntStop("driving by hand");

  if (cmd == "/home" || cmd == "/fw" || cmd == "/bw" || cmd == "/tl" ||
      cmd == "/tr" || cmd == "/relax") {
    doMove(cmd.substring(1));
    logLine("[LEGS] %s", cmd.c_str() + 1);
  } else {
    logLine("[CMD]  unknown '%s'", cmd.c_str());
  }
}

// Serial and the web log in one call, so they can't drift apart.
void logLine(const char *fmt, ...) {
  char *slot = logRing[logCount % LOG_LINES];

  // Seconds since boot up front. The gaps between lines are what tell you
  // where the time actually went.
  int n = snprintf(slot, LOG_LINE_LEN, "%8.2f  ", millis() / 1000.0f);

  va_list args;
  va_start(args, fmt);
  vsnprintf(slot + n, LOG_LINE_LEN - n, fmt, args);
  va_end(args);

  logCount++;
  Serial.println(slot);
}

void setupCamera() {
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
  config.grab_mode = CAMERA_GRAB_LATEST;
  // XGA for the stills (finds, voice commands): one notch up from SVGA for a
  // sharper box, still 4:3 so the rotated web views and the zone maths are
  // untouched. Hunts drop to VGA per sweep frame - see setFrameSize().
  config.frame_size = FRAMESIZE_XGA;
  config.jpeg_quality = 12;
  config.fb_count = 2;
  config.fb_location = CAMERA_FB_IN_PSRAM;

  logLine("[CAM] init...");
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    logLine("[CAM] init failed: 0x%x", err);
    return;
  }
  logLine("[CAM] init OK (XGA, quality 12)");

  // The sensor delivers its (sideways) frames vertically flipped, which after
  // the server's 90° anticlockwise upright turns into a horizontal mirror:
  // objects on Otto's left landed on the right of the frame, so zone - and
  // every left/right decision built on it - came out swapped, and the web
  // views showed a mirrored room. Flipping at the sensor fixes the model's
  // input, the saved captures and the live page in one place.
  sensor_t *s = esp_camera_sensor_get();
  if (s) s->set_vflip(s, 1);

  cameraReady = true;
}

void setupMic() {
  i2s_config_t config = {};
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
  config.sample_rate = SAMPLE_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  // The mic is a single PDM channel. ONLY_LEFT gives us packed mono samples
  // instead of a stereo stream with every other sample empty.
  config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = 8;
  config.dma_buf_len = 512;  // frames per buffer, so 8x1KB of DMA
  config.use_apll = false;
  config.tx_desc_auto_clear = false;
  config.fixed_mclk = 0;

  logLine("[MIC] init...");
  esp_err_t err = i2s_driver_install(I2S_NUM_0, &config, 0, nullptr);
  if (err != ESP_OK) {
    logLine("[MIC] driver install failed: 0x%x", err);
    return;
  }

  // PDM has no bit clock. The mic's clock rides on WS, data comes back on DIN.
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = I2S_PIN_NO_CHANGE;
  pins.ws_io_num = MIC_CLK_PIN;
  pins.data_out_num = I2S_PIN_NO_CHANGE;
  pins.data_in_num = MIC_DATA_PIN;

  err = i2s_set_pin(I2S_NUM_0, &pins);
  if (err != ESP_OK) {
    logLine("[MIC] set_pin failed: 0x%x", err);
    i2s_driver_uninstall(I2S_NUM_0);
    return;
  }

  // Matches the driver default, stated so the clock ratio isn't a mystery.
  i2s_set_pdm_rx_down_sample(I2S_NUM_0, I2S_PDM_DSR_8S);

  logLine("[MIC] init OK - %d Hz, 16-bit mono, clk=%d din=%d", SAMPLE_RATE,
          MIC_CLK_PIN, MIC_DATA_PIN);
  micReady = true;
}

void setupSpeaker() {
  i2s_config_t config = {};
  config.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = SAMPLE_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  // Stereo frames. The DAC is stereo and the speaker is on one channel of the
  // amp, so mono samples get written to both slots rather than guessing which.
  config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  config.dma_buf_count = SPK_DMA_BUFS;
  config.dma_buf_len = SPK_DMA_LEN;
  config.use_apll = false;
  // An underrun goes quiet instead of repeating the last buffer, which would
  // otherwise be a buzz that sounds like a hardware fault.
  config.tx_desc_auto_clear = true;
  config.fixed_mclk = 0;
  // Stated rather than left at zero. The driver does default it, but this is
  // the one field that differs between here and the bring-up test that worked,
  // and a clock ratio is not something to leave implicit.
  config.mclk_multiple = I2S_MCLK_MULTIPLE_256;

  logLine("[SPK] init...");
  esp_err_t err = i2s_driver_install(I2S_NUM_1, &config, 0, nullptr);
  if (err != ESP_OK) {
    logLine("[SPK] driver install failed: 0x%x", err);
    return;
  }

  // No MCLK. The DAC's own PLL works off BCK and sounds better than a clock we
  // can't divide cleanly - see the SPK_BCLK comment up top.
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = SPK_BCLK;
  pins.ws_io_num = SPK_LRCK;
  pins.data_out_num = SPK_DOUT;
  pins.data_in_num = I2S_PIN_NO_CHANGE;

  err = i2s_set_pin(I2S_NUM_1, &pins);
  if (err != ESP_OK) {
    logLine("[SPK] set_pin failed: 0x%x", err);
    i2s_driver_uninstall(I2S_NUM_1);
    return;
  }

  // Stopped until there's something to say.
  //
  // This is what the buzz was. i2s_driver_install() leaves the TX channel
  // running, and a running channel with nothing being written keeps clocking
  // whatever the DMA descriptors happen to hold - which off a cold boot is not
  // silence. The bring-up test never showed it because it played a tone
  // immediately and then kept being fed; here there are minutes between
  // phrases, and every one of them was audible.
  i2s_zero_dma_buffer(I2S_NUM_1);
  i2s_stop(I2S_NUM_1);

  logLine("[SPK] init OK - I2S1, bck=%d lrck=%d dout=%d", SPK_BCLK, SPK_LRCK,
          SPK_DOUT);
  speakerReady = true;
}

// A short beep, generated on the board with no server involved.
//
// This is the diagnostic that splits the two halves of the problem. If the beep
// sounds, the DAC, the amp, the wiring and the I2S config are all fine and any
// silence afterwards is the network or the server. If the beep doesn't sound,
// nothing about /say is worth investigating yet.
void spkBeep(float hz, uint32_t ms) {
  if (!speakerReady) return;

  static int16_t buf[128 * 2];
  const uint32_t total = SAMPLE_RATE * ms / 1000;
  const float peak = 0.25f * 32767.0f;  // quieter than speech; it's a chime
  double phase = 0.0;
  uint32_t done = 0;

  i2s_start(I2S_NUM_1);
  while (done < total) {
    uint32_t n = total - done;
    if (n > 128) n = 128;
    for (uint32_t i = 0; i < n; i++) {
      int16_t s = (int16_t)(peak * sinf((float)phase));
      phase += 2.0 * M_PI * hz / SAMPLE_RATE;
      if (phase > 2.0 * M_PI) phase -= 2.0 * M_PI;
      buf[i * 2] = buf[i * 2 + 1] = s;
    }
    size_t written = 0;
    i2s_write(I2S_NUM_1, buf, n * 2 * sizeof(int16_t), &written,
              pdMS_TO_TICKS(500));
    done += n;
  }
  i2s_zero_dma_buffer(I2S_NUM_1);
  i2s_stop(I2S_NUM_1);

  // Don't let the ears mistake our own chime for the start of a command.
  earsMuteUntil = millis() + EARS_MUTE_MS;
}

// Percent-encodes a query value. The core has no urlEncode on 2.0.17, and an
// object name has a space in it more often than not.
static String urlEncode(const String &in) {
  static const char *hex = "0123456789ABCDEF";
  String out;
  out.reserve(in.length() * 3);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      out += '%';
      out += hex[(c >> 4) & 0x0F];
      out += hex[c & 0x0F];
    }
  }
  return out;
}

// Asks the server to say something, and plays it.
//
// The server synthesises with Windows SAPI and hands back raw 16kHz mono PCM -
// the same format the mic records, so nothing is resampled at either end. See
// server/say.py.
//
// Downloaded whole, then played. Streaming it into the DAC as it arrived is
// the obvious design and it stuttered: 16kHz 16-bit mono leaves the DAC at
// 32KB/s, the link doesn't dependably beat that, and the moment it doesn't the
// DMA runs dry mid-word. Measured at 2435ms of audio taking 12326ms to fetch,
// so most of what came out of the speaker was underrun. A phrase is 30-100KB
// against 8MB of PSRAM, so buffering costs nothing and makes playback immune
// to whatever the network is doing.
//
// This blocks for the download plus the phrase. That's deliberate - it's only
// called on outcomes, where there's nothing else to do anyway, and the
// alternative is a playback task and a queue for no gain. The web log stops
// updating while it talks, the same way it already stops during a search.
void say(const String &text) {
  if (!speakerReady || WiFi.status() != WL_CONNECTED || !text.length()) return;

  String url = String("http://") + SERVER_HOST + ":" + SERVER_PORT +
               "/say?text=" + urlEncode(text);

  HTTPClient http;
  http.begin(url);
  http.setTimeout(10000);

  uint32_t started = millis();
  int code = http.GET();
  if (code != 200) {
    logLine("[SAY] HTTP %d - \"%s\"", code, text.c_str());
    http.end();
    return;
  }

  // /say always sets Content-Length, so an unknown or absurd size means we're
  // not talking to the server we think we are.
  int total = http.getSize();
  if (total <= 0 || total > SAY_MAX_BYTES) {
    logLine("[SAY] refusing %d byte body - \"%s\"", total, text.c_str());
    http.end();
    return;
  }

  uint8_t *pcm = (uint8_t *)ps_malloc(total);
  if (!pcm) {
    logLine("[SAY] no room for %d bytes", total);
    http.end();
    return;
  }

  WiFiClient *stream = http.getStreamPtr();
  int got = 0;
  uint32_t lastData = millis();
  while (got < total) {
    size_t avail = stream->available();
    if (!avail) {
      // Ten seconds without a byte, not ten seconds overall - a slow link is
      // survivable now that nothing is playing yet, a dead one isn't.
      if (millis() - lastData > 10000) {
        logLine("[SAY] stalled at %d/%d bytes", got, total);
        break;
      }
      delay(1);
      continue;
    }
    if (avail > (size_t)(total - got)) avail = total - got;
    int n = stream->readBytes(pcm + got, avail);
    if (n > 0) {
      got += n;
      lastData = millis();
    }
  }
  http.end();
  uint32_t fetched = millis() - started;

  // A short phrase is better than none, so play whatever arrived. The log line
  // above has already said it was short.
  const size_t samples = got / sizeof(int16_t);
  if (!samples) {
    free(pcm);
    return;
  }

  // Only clock the DAC while there's audio for it. See setupSpeaker().
  i2s_start(I2S_NUM_1);

  // Static, not stack. say() is reached from inside a web handler, which is
  // already several frames deep, and a KB of buffer there is worth avoiding
  // when only one phrase ever plays at a time.
  static int16_t stereo[SPK_DMA_LEN * 2];
  const int16_t *in = (const int16_t *)pcm;

  for (size_t at = 0; at < samples;) {
    size_t n = samples - at;
    if (n > SPK_DMA_LEN) n = SPK_DMA_LEN;
    for (size_t i = 0; i < n; i++)
      stereo[i * 2] = stereo[i * 2 + 1] = (int16_t)(in[at + i] * SPK_GAIN);

    // No timeout worth having: the only thing this waits on is the DAC
    // consuming what's already queued, which it does at a fixed rate.
    size_t written = 0;
    i2s_write(I2S_NUM_1, stereo, n * 2 * sizeof(int16_t), &written,
              portMAX_DELAY);
    at += n;
  }

  // i2s_write returns once the samples are queued in DMA, not once they've
  // been clocked out, so stopping straight after the last one lops 128ms off
  // the end of every phrase. Queueing a full DMA's worth of silence can only
  // complete once the real audio ahead of it has played, and then the silence
  // needs its own time to drain.
  memset(stereo, 0, sizeof(stereo));
  for (int i = 0; i < SPK_DMA_BUFS; i++) {
    size_t written = 0;
    i2s_write(I2S_NUM_1, stereo, sizeof(stereo), &written, portMAX_DELAY);
  }
  delay(SPK_DMA_MS);

  i2s_zero_dma_buffer(I2S_NUM_1);
  i2s_stop(I2S_NUM_1);
  free(pcm);

  // The mic sits a hand's width from the speaker, so anything we say is loud
  // enough to trip the gate. Deaf until the room has gone quiet again.
  earsMuteUntil = millis() + EARS_MUTE_MS;

  // Throughput, because it's the number that decides whether this sounds
  // right. Anything under 32000 B/s would have stuttered on the old streaming
  // path; it no longer matters, but it's still the health of the link.
  logLine("[SAY] \"%s\" %ums audio, %d bytes in %lums (%lu B/s)", text.c_str(),
          (unsigned)(samples * 1000 / SAMPLE_RATE), got, fetched,
          fetched ? (unsigned long)got * 1000 / fetched : 0UL);
}

// These modules ship at one of these two. Probe rather than assume - a full
// bus scan belongs in a diagnostic sketch, not in the product.
static const uint8_t LCD_ADDRS[] = {0x27, 0x3F};

void setupLcd() {
  Wire.begin(LCD_SDA, LCD_SCL);

  uint8_t addr = 0;
  for (uint8_t candidate : LCD_ADDRS) {
    Wire.beginTransmission(candidate);
    if (Wire.endTransmission() == 0) {
      addr = candidate;
      break;
    }
  }
  if (!addr) {
    logLine("[LCD] nothing at 0x27 or 0x3F - carrying on without a display");
    return;
  }

  lcd = new LiquidCrystal_PCF8574(addr);

  // An HD44780 wants ~40ms after power-up before it accepts the init sequence,
  // and the S3 boots faster than that. Wait rather than race it.
  delay(100);
  lcd->begin(LCD_COLS, LCD_ROWS);

  // begin() calls Wire.begin() with no arguments, which re-runs I2C setup on
  // this variant's default pins - the same GPIO5/6 we asked for. Set the clock
  // afterwards so ours sticks: long jumper leads are marginal at 400kHz.
  Wire.setClock(100000);

  // begin() returns void, so it proves nothing. This does.
  if (!lcd->isConnected()) {
    logLine("[LCD] 0x%02X stopped responding after init - no display", addr);
    delete lcd;
    lcd = nullptr;
    return;
  }

  lcd->setBacklight(255);
  lcd->clear();

  // The eyes need somewhere to draw themselves before any screen asks for one.
  face::begin(lcd);
  logLine("[LCD] ready at 0x%02X", addr);
}

// Two lines, no wrapping. Long lines get truncated rather than spilling into
// the line underneath, which is the one you actually read. The truncated text
// is kept so lcdReinit() can repaint a screen the display lost.
static char lcdTop[LCD_COLS + 1] = "";
static char lcdBottom[LCD_COLS + 1] = "";

static void lcdText(const char *top, const char *bottom) {
  snprintf(lcdTop, sizeof(lcdTop), "%s", top);
  lcd->setCursor(0, 0);
  lcd->print(lcdTop);

  snprintf(lcdBottom, sizeof(lcdBottom), "%s", bottom);
  lcd->setCursor(0, 1);
  lcd->print(lcdBottom);
}

// The LCD shares its battery pack with the servos, and a deep enough sag
// resets the HD44780 mid-move - it comes back showing its power-on blocks and
// stays that way. The PCF8574 rides the sag out and keeps ACKing, so there's
// nothing to poll: isConnected() says fine while the screen says bricks.
// Instead, every servo move re-runs the init once the legs stop. ~30ms against
// a move that took seconds, and if the display never actually reset, all it
// does is repaint the screen that was already up.
void lcdReinit() {
  if (!lcd) return;

  lcd->begin(LCD_COLS, LCD_ROWS);
  Wire.setClock(100000);  // begin() reset it - see setupLcd()
  lcd->setBacklight(255);
  lcd->clear();

  // A reset display forgot its CGRAM, so the glyph cache is stale: make
  // face::set() re-upload by re-beginning, then put back whatever was up.
  face::Gaze was = face::current();
  face::begin(lcd);
  if (faceOnScreen) {
    face::set(was);
    face::draw();
  } else {
    // Not through lcdText() - snprintf'ing a buffer onto itself is UB, and
    // these are already truncated to fit.
    lcd->setCursor(0, 0);
    lcd->print(lcdTop);
    lcd->setCursor(0, 1);
    lcd->print(lcdBottom);
  }
}

// Text instead of the face. Boot messages, the IP and hardware failures are
// worth interrupting the eyes for; everything else goes to the dashboard.
void lcdShow(const char *top, const char *bottom) {
  if (!lcd) return;
  faceOnScreen = false;
  idleFace = false;
  screenSince = millis();
  lcd->clear();
  lcdText(top, bottom);
}

// The screen the product lives on: nothing but a pair of eyes, pointing at
// wherever the object turned out to be. The words - object names, captions,
// progress - are on the web dashboard, where there's room for them.
void lcdFace(face::Gaze gaze) {
  if (!lcd) return;
  face::set(gaze);
  lcd->clear();
  face::draw();
  faceOnScreen = true;
  idleFace = false;
  screenSince = millis();
}

// Where Otto sits between jobs. This is the one screen that animates.
void lcdIdle() {
  if (!lcd) return;
  lcdFace(face::GAZE_CENTRE);
  idleFace = true;  // lcdFace() clears it; this screen is the exception
  idleNextBlink = millis() + IDLE_BLINK_MS;
}

// Somewhere for the eyes to look while nothing is happening. A face that never
// moves reads as a crashed board, and a wander is cheaper than a real idle
// animation: changing expression is 32 bytes of CGRAM, not a redraw.
static face::Gaze idleGaze() {
  static const face::Gaze WANDER[] = {face::GAZE_CENTRE, face::GAZE_LEFT,
                                      face::GAZE_CENTRE, face::GAZE_RIGHT};
  static uint8_t at = 0;
  at = (at + 1) % 4;
  return WANDER[at];
}

// Called from loop() whenever nothing more important is going on. Blinks any
// face that's on screen; the idle face also wanders after each blink.
static void idleTick() {
  if (!lcd || !bootDone) return;
  uint32_t now = millis();

  // Whatever text was up - the boot IP, a failure - has been up long enough.
  // Back to the eyes.
  if (!idleFace && (int32_t)(now - screenSince) >= SCREEN_HOLD_MS) {
    lcdIdle();
    return;
  }

  if (!faceOnScreen || (int32_t)(now - idleNextBlink) < 0) return;

  // The eyes are already on screen, so a blink is two CGRAM uploads and a
  // pause. Nothing is cleared and no text is reprinted.
  face::blink();
  idleNextBlink = now + IDLE_BLINK_MS;

  // A result stays looking where the object was. Only the ready screen wanders.
  if (idleFace) face::set(idleGaze());
}

// The zone, said out loud - the eyes point the way, the speaker names it.
// Zones are in Otto's frame (the camera looks where he does), so the words
// are "my", not "your": a listener facing him has left and right the other
// way round, and "my left" stays true from wherever they stand.
static const char *zoneSpoken(const char *zone) {
  if (!zone) return "somewhere in view";
  if (!strcmp(zone, "left")) return "on my left";
  if (!strcmp(zone, "right")) return "on my right";
  return "straight ahead";
}

// The one thing that stops the legs and the camera coexisting.
//
// On the S3 the camera generates its XCLK with LEDC timer 0, channel 0 - see
// setupCamera()'s ledc_channel/ledc_timer fields. ESP32Servo, left alone,
// allocates timers from 0 upwards, and the servos would take the camera's
// clock out from under it. allocateTimer(1..3) switches the library into
// explicit mode and hands it everything except timer 0. Four servos at 50Hz
// fit in timers 1 and 2 with room to spare - the S3 has eight LEDC channels,
// two per timer.
//
// It follows that this must run after setupCamera(), and that a missing camera
// is not a reason to skip it.
void setupLegs() {
  ESP32PWM::allocateTimer(1);
  ESP32PWM::allocateTimer(2);
  ESP32PWM::allocateTimer(3);

  bot.init(LEG_LEFT_LEG, LEG_RIGHT_LEG, LEG_LEFT_FOOT, LEG_RIGHT_FOOT);

  // Everything the legs need was measured on this body by legs_test.cpp and
  // left in NVS, so it survives a reflash of either firmware. The defaults
  // below are stock Otto values, which walk badly on a robot this top-heavy -
  // if the log shows them, the legs have never been calibrated on this board.
  prefs.begin("otto-cal", true);
  int trimLeftLeg = prefs.getInt("YL", 0);
  int trimRightLeg = prefs.getInt("YR", 0);
  int trimLeftFoot = prefs.getInt("RL", 0);
  int trimRightFoot = prefs.getInt("RR", 0);
  int hipSwing = prefs.getInt("GH", 30);
  int footRoll = prefs.getInt("GF", 20);
  int footLift = prefs.getInt("GL", 4);
  int turnBias = prefs.getInt("GW", 10);
  turnBiasLeft = prefs.getInt("GWL", turnBias);
  turnBiasRight = prefs.getInt("GWR", turnBias);
  gaitPeriodMs = prefs.getInt("GT", 1000);
  // Not a gait number, but it lives with them: it's tuned against the same
  // body on the same floor, and /settle writes it here.
  settleMs = prefs.getInt("ST", settleMs);
  // Same again - tuned against this room's noise floor, written by /vad.
  vadThreshold = prefs.getInt("VT", vadThreshold);
  // Direction flips found with legs_test - this Otto's legs are not a
  // mirrored pair, and without the flip the walk rocks his feet in place
  // instead of leaning him onto one of them. One bit per servo, in init()
  // order: 1 left leg, 2 right leg, 4 left foot, 8 right foot.
  int flips = prefs.getInt("INV", 0);
  prefs.end();
  bot.setTrims(trimLeftLeg, trimRightLeg, trimLeftFoot, trimRightFoot);
  bot.setGait(hipSwing, footRoll, footLift, turnBias);
  bot.setTurnBias(turnBiasLeft, turnBiasRight);
  bot.setInvert(flips & 1, flips & 2, flips & 4, flips & 8);

  legsReady = true;
  logLine("[LEGS] D0-D3 on LEDC timers 1-3, trims %d/%d/%d/%d", trimLeftLeg,
          trimRightLeg, trimLeftFoot, trimRightFoot);
  logLine("[LEGS] gait hip %d foot %d lift %d turn L%d/R%d period %dms settle %dms",
          hipSwing, footRoll, footLift, turnBiasLeft, turnBiasRight,
          gaitPeriodMs, settleMs);
  if (flips)
    logLine("[LEGS] direction flips 0x%x (LL/RL/LF/RF = %d%d%d%d)", flips,
            !!(flips & 1), !!(flips & 2), !!(flips & 4), !!(flips & 8));
  if (!trimLeftLeg && !trimRightLeg && !trimLeftFoot && !trimRightFoot)
    logLine("[LEGS] trims all zero - calibrate with the OttoLegsCalibrate sketch");

  bot.home();
  // Standing still on four loaded servos is a steady draw the camera and WiFi
  // also want. Go limp until there's a reason to move.
  bot.detachServos();
}

void setupWiFi() {
  Serial.printf("[WIFI] connecting to '%s'", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    logLine("[WIFI] failed after %d attempts", attempts);
    return;
  }

  // Modem sleep parks the radio between beacons, so every ACK waits for the
  // next wake. It caps the link at a few KB/s, which is below the 32KB/s a
  // 16kHz phrase plays at - the speaker stutters because the audio arrives
  // slower than it comes out. Costs about 40mA to leave the radio awake.
  //
  // After association, not before. Called between mode() and begin() the
  // setting is applied to a driver that then re-applies its own on connect,
  // so it silently doesn't stick - which is exactly how this got missed the
  // first time. Read it back rather than trusting the call.
  esp_wifi_set_ps(WIFI_PS_NONE);
  wifi_ps_type_t ps = WIFI_PS_MAX_MODEM;
  esp_wifi_get_ps(&ps);

  logLine("[WIFI] connected as %s, %d dBm, power save %s",
          WiFi.localIP().toString().c_str(), WiFi.RSSI(),
          ps == WIFI_PS_NONE ? "off" : "ON - link will be slow");
}

// Prove the server is reachable before blaming the POST.
bool checkServer() {
  String url = String("http://") + SERVER_HOST + ":" + SERVER_PORT + "/health";
  logLine("[HTTP] GET %s", url.c_str());

  HTTPClient http;
  http.setTimeout(5000);
  http.begin(url);
  int code = http.GET();
  bool ok = code == 200;
  if (ok)
    logLine("[HTTP] server reachable");
  else
    logLine("[HTTP] server unreachable (%d) - uvicorn running? port %d open?",
            code, SERVER_PORT);
  http.end();
  return ok;
}

// Little-endian field writers. The WAV header is fixed-format, so building it
// by hand beats pulling in a library.
static void put32(uint8_t *p, uint32_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
  p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}
static void put16(uint8_t *p, uint16_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
}

static void writeWavHeader(uint8_t *p, uint32_t pcmBytes) {
  const uint16_t channels = 1;
  const uint16_t bitsPerSample = 16;
  const uint32_t byteRate = SAMPLE_RATE * channels * bitsPerSample / 8;

  memcpy(p, "RIFF", 4);
  put32(p + 4, 36 + pcmBytes);       // everything after this field
  memcpy(p + 8, "WAVEfmt ", 8);
  put32(p + 16, 16);                 // fmt chunk size
  put16(p + 20, 1);                  // PCM, uncompressed
  put16(p + 22, channels);
  put32(p + 24, SAMPLE_RATE);
  put32(p + 28, byteRate);
  put16(p + 32, channels * bitsPerSample / 8);  // block align
  put16(p + 34, bitsPerSample);
  memcpy(p + 36, "data", 4);
  put32(p + 40, pcmBytes);
}

// Reads mic samples into wavBuffer's PCM area, from byte `offset` to the end.
// The caller owns i2s start/stop - the button recording starts from silence,
// the VAD-triggered one arrives with the mic already running and a pre-roll
// already in place.
static bool fillPcm(size_t offset) {
  int16_t *samples = (int16_t *)(wavBuffer + WAV_HEADER_SIZE);
  size_t filled = offset;
  while (filled < PCM_BYTES) {
    size_t got = 0;
    esp_err_t err = i2s_read(I2S_NUM_0, (uint8_t *)samples + filled,
                             PCM_BYTES - filled, &got, pdMS_TO_TICKS(1000));
    if (err != ESP_OK) {
      logLine("[MIC] read failed at %u bytes: 0x%x", (unsigned)filled, err);
      return false;
    }
    if (got == 0) {
      logLine("[MIC] read timed out at %u bytes - no clock?", (unsigned)filled);
      return false;
    }
    filled += got;
  }
  return true;
}

// DC-correct and gain the assembled clip, then put the header on. After this
// wavBuffer is POST-ready and /last.wav can play it back.
static void finishClip(uint32_t startedMs) {
  int16_t *samples = (int16_t *)(wavBuffer + WAV_HEADER_SIZE);

  // PDM mics carry a DC bias that eats headroom the gain stage needs. Measure
  // it across the whole clip, then take it out.
  int64_t sum = 0;
  for (size_t i = 0; i < SAMPLE_COUNT; i++) sum += samples[i];
  int32_t dc = (int32_t)(sum / (int64_t)SAMPLE_COUNT);

  int32_t peak = 0;
  uint64_t sumSq = 0;
  uint32_t clipped = 0;

  for (size_t i = 0; i < SAMPLE_COUNT; i++) {
    int32_t v = ((int32_t)samples[i] - dc) * micGain;
    if (v > 32767) { v = 32767; clipped++; }
    if (v < -32768) { v = -32768; clipped++; }
    samples[i] = (int16_t)v;

    int32_t mag = v < 0 ? -v : v;
    if (mag > peak) peak = mag;
    sumSq += (uint64_t)((int64_t)v * v);
  }

  writeWavHeader(wavBuffer, PCM_BYTES);

  lastMic.dc = dc;
  lastMic.peak = (int16_t)peak;
  lastMic.rms = (int16_t)sqrt((double)(sumSq / SAMPLE_COUNT));
  lastMic.clipped = clipped;
  lastMic.elapsedMs = millis() - startedMs;
  haveClip = true;
}

// Fills wavBuffer with a header and 3s of gained, DC-corrected PCM.
bool record() {
  uint32_t started = millis();

  i2s_start(I2S_NUM_0);

  // The mic's first samples are a startup thump, not sound. Bin 100ms of them
  // before we start keeping anything.
  uint8_t scratch[1024];
  size_t discarded = 0;
  while (discarded < SAMPLE_RATE / 10 * sizeof(int16_t)) {
    size_t got = 0;
    if (i2s_read(I2S_NUM_0, scratch, sizeof(scratch), &got, pdMS_TO_TICKS(200)) != ESP_OK)
      break;
    discarded += got;
  }

  bool ok = fillPcm(0);
  i2s_stop(I2S_NUM_0);
  if (!ok) return false;

  finishClip(started);
  return true;
}

void printMicStats() {
  // A 20-cell bar off the RMS. Silence and speech should look obviously
  // different - if they don't, the mic isn't hearing you.
  int cells = (int)((float)lastMic.rms / 3000.0f * 20.0f);
  if (cells > 20) cells = 20;
  char bar[21];
  for (int i = 0; i < 20; i++) bar[i] = i < cells ? '#' : '.';
  bar[20] = '\0';

  logLine("[MIC] %u bytes in %ums  gain=%dx dc=%ld", (unsigned)WAV_BYTES,
          (unsigned)lastMic.elapsedMs, micGain, (long)lastMic.dc);
  logLine("[MIC] peak=%d rms=%d clipped=%u  [%s]", lastMic.peak, lastMic.rms,
          (unsigned)lastMic.clipped, bar);

  // Worth knowing before you blame the model for a nonsense transcript.
  if (lastMic.peak < 200)
    logLine("[MIC] *** near silence - raise gain with '+' or check wiring ***");
  if (lastMic.clipped > SAMPLE_COUNT / 100)
    logLine("[MIC] *** clipping badly - lower gain with '-' ***");
}

// The first frames after a pause carry stale exposure. Take and drop a few so
// the frame that actually gets sent is metered for what it's looking at.
static void warmFrames() {
  for (int i = 0; i < 3; i++) {
    camera_fb_t *warm = esp_camera_fb_get();
    if (warm) esp_camera_fb_return(warm);
    delay(60);
  }
}

// Capture a frame and POST it, with whatever form fields the endpoint wants.
// Both /locate and /search_step take the same multipart shape - the only
// difference is which fields go in it, so one function builds both.
//
// Assumes record() has already run if useVoice is set. Leaves the reply body
// in lastResult and returns the HTTP status, or a negative HTTPClient error.
// warmup=false says the caller already ran warmFrames() - a hunt step does it
// inside the settle window, where it's free.
int postFrame(const char *path, bool useVoice, const String &object,
              const char *session, bool reset, bool warmup) {
  lastResult = "";

  // Settle exposure, then take the frame we actually send.
  if (warmup) warmFrames();

  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) {
    logLine("[CAM] capture failed");
    lcdShow("camera error", "capture failed");
    lastResult = "{\"found\":false,\"detail\":\"capture failed\"}";
    return -1;
  }
  logLine("[CAM] %ux%u %u bytes", fb->width, fb->height, (unsigned)fb->len);

  // Keep a copy for the browser before the buffer goes back to the driver.
  uint8_t *copy = (uint8_t *)ps_realloc(lastFrame, fb->len);
  if (copy) {
    lastFrame = copy;
    memcpy(lastFrame, fb->buf, fb->len);
    lastFrameLen = fb->len;
  }

  const String boundary = "----ottofinder";
  const String dash = "--" + boundary + "\r\n";

  // Text fields first, then audio, then the image. The server reads them by
  // name, so the order is only for our own benefit when reading a capture.
  String head;
  if (object.length())
    head += dash + "Content-Disposition: form-data; name=\"object\"\r\n\r\n" +
            object + "\r\n";
  if (session)
    head += dash + "Content-Disposition: form-data; name=\"session\"\r\n\r\n" +
            session + "\r\n";
  if (reset)
    head += dash + "Content-Disposition: form-data; name=\"reset\"\r\n\r\ntrue\r\n";
  if (useVoice)
    head += dash +
            "Content-Disposition: form-data; name=\"audio\"; "
            "filename=\"clip.wav\"\r\n"
            "Content-Type: audio/wav\r\n\r\n";

  // The WAV body needs a closing CRLF of its own; the text fields wrote theirs
  // already.
  String mid = String(useVoice ? "\r\n" : "") + dash +
               "Content-Disposition: form-data; name=\"image\"; "
               "filename=\"frame.jpg\"\r\n"
               "Content-Type: image/jpeg\r\n\r\n";
  String tail = "\r\n--" + boundary + "--\r\n";

  size_t audioLen = useVoice ? WAV_BYTES : 0;
  size_t bodyLen =
      head.length() + audioLen + mid.length() + fb->len + tail.length();
  uint8_t *body = (uint8_t *)ps_malloc(bodyLen);
  if (!body) {
    logLine("[HTTP] out of memory building request");
    lcdShow("out of memory", "");
    esp_camera_fb_return(fb);
    lastResult = "{\"found\":false,\"detail\":\"out of memory\"}";
    return -1;
  }

  size_t at = 0;
  memcpy(body + at, head.c_str(), head.length());          at += head.length();
  if (audioLen) { memcpy(body + at, wavBuffer, audioLen);  at += audioLen; }
  memcpy(body + at, mid.c_str(), mid.length());            at += mid.length();
  memcpy(body + at, fb->buf, fb->len);                     at += fb->len;
  memcpy(body + at, tail.c_str(), tail.length());
  esp_camera_fb_return(fb);

  String url = String("http://") + SERVER_HOST + ":" + SERVER_PORT + path;
  if (useVoice)
    logLine("[HTTP] POST %s voice, %u bytes", path, (unsigned)bodyLen);
  else
    logLine("[HTTP] POST %s '%s', %u bytes", path, object.c_str(),
            (unsigned)bodyLen);

  // Persistent, with keep-alive: end() then leaves the socket open, so the
  // next step talks to a server it's already connected to instead of paying
  // for a fresh TCP handshake. A hunt does this a dozen times in a row.
  static HTTPClient http;
  http.setReuse(true);
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.begin(url);
  http.addHeader("Content-Type", "multipart/form-data; boundary=" + boundary);

  uint32_t started = millis();
  int code = http.POST(body, bodyLen);
  uint32_t elapsed = millis() - started;
  String payload = code > 0 ? http.getString() : String();
  http.end();
  free(body);

  if (code != 200) {
    logLine("[HTTP] failed: %d in %lums", code, elapsed);
    if (payload.length()) logLine("[HTTP] %s", payload.c_str());
    char detail[LCD_COLS + 1];
    snprintf(detail, sizeof(detail), "HTTP %d", code);
    lcdShow("server error", detail);
    lastResult = String("{\"found\":false,\"detail\":\"HTTP ") + code + "\"}";
    return code;
  }

  logLine("[HTTP] 200 in %lums", elapsed);
  lastResult = payload;
  return 200;
}

// Record, if this is a voice search. Shared by the one-shot search and the
// first step of a hunt. Returns false if there's no usable clip.
static bool recordClip() {
  // The ears hold the mic between commands. record() wants to start it from
  // silence, so hand it over first.
  earsStop();
  if (!micReady || !wavBuffer) {
    logLine("[MIC] not available - type an object name instead");
    lcdShow("no mic", "type a name");
    lastResult = "{\"found\":false,\"detail\":\"mic not available\"}";
    return false;
  }
  logLine("[MIC] recording %ds - talk now...", RECORD_SECONDS);
  // On screen before the recording starts, not after - it's the cue to talk.
  // Eyes wide open and straight at you while it listens.
  lcdFace(face::GAZE_CENTRE);
  if (!record()) {
    logLine("[MIC] record failed");
    lcdShow("record failed", "check the mic");
    lastResult = "{\"found\":false,\"detail\":\"record failed\"}";
    return false;
  }
  printMicStats();
  return true;
}

// The tail every find shares: log it, show it, say it. useVoice says the
// object name came out of a transcript, so it becomes the standing target -
// the transcribe-once pattern the hunt sweeps on. Shared by the one-shot
// search and the hands-free "find" intent.
static void presentResult(JsonDocument &doc, bool useVoice) {
  bool found = doc["found"] | false;
  const char *name = doc["object"] | "?";
  const char *zone = doc["zone"] | "?";
  const char *confidence = doc["confidence"] | "unknown";

  // Board time versus server time. postFrame() logged the total; the gap
  // between the two is ours. If it's small, the wait is the model rather than
  // your network - worth knowing before you go tuning WiFi.
  logLine("[HTTP] server spent %dms of that", (int)(doc["latency_ms"] | 0));

  if (useVoice && strcmp(name, "?") != 0) target = name;

  if (found) {
    logLine("[FOUND] %s -> %s (confidence %s)", name, zone, confidence);
    if (!doc["pixels"].isNull())
      logLine("[BOX]   x %d-%d  y %d-%d", (int)doc["pixels"]["xmin"],
              (int)doc["pixels"]["xmax"], (int)doc["pixels"]["ymin"],
              (int)doc["pixels"]["ymax"]);

    // The whole point of the display: which way to look. The eyes say it
    // faster than words would, and the name is in the log and the speech.
    lcdFace(face::fromZone(zone));
    // Screen first, then speech. The screen is instant and the phrase takes a
    // second or two, so this order means the answer is already readable while
    // he's still saying it.
    say(String(name) + ", " + zoneSpoken(zone));
  } else {
    logLine("[MISS]  no %s in this frame", name);
    lcdFace(face::GAZE_SAD);
    say(String("I can't see the ") + name);
  }
}

// One shot. Voice: record, then capture, then send both. Text: capture and
// send the object name, which is the path a hunt sweeps on.
void runSearch(bool useVoice, const String &object) {
  if (useVoice && !recordClip()) return;

  // Pupils up: thinking. This is the screen that's up for the whole model round
  // trip, which is the 3-12s the board looks like it's doing nothing.
  lcdFace(face::GAZE_UP);

  if (postFrame("/locate", useVoice, useVoice ? String() : object, nullptr,
                false) != 200)
    return;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, lastResult);
  if (err) {
    logLine("[JSON] parse failed: %s", err.c_str());
    lcdShow("bad reply", "see the log");
    return;
  }

  const char *heard = doc["transcript"] | "";
  if (strlen(heard)) logLine("[HEARD] \"%s\"", heard);

  presentResult(doc, useVoice);
}

// ---------------------------------------------------------------------------
// Hands-free listening
//
// While the board is idle the mic keeps running and loop() feeds earsTick()
// one 32ms chunk at a time. The gate is nothing cleverer than gained RMS over
// a threshold, EARS_HOT chunks in a row - the model on the other end of
// /command is what decides whether the sound meant anything, and "none" comes
// back for free chat and room noise. The chunks that tripped the gate ride
// along as pre-roll, so the clip starts just before the first word.
// ---------------------------------------------------------------------------

void earsStart() {
  if (earsRunning || !micReady) return;
  i2s_start(I2S_NUM_0);

  // Drain whatever the DMA held from before the pause, then bin the startup
  // thump, so the gate only ever sees live room audio.
  uint8_t junk[1024];
  size_t got;
  do {
    got = 0;
    i2s_read(I2S_NUM_0, junk, sizeof(junk), &got, 0);
  } while (got == sizeof(junk));

  earsDiscard = 4;
  earsRingAt = 0;
  earsRingFilled = 0;
  vadHot = 0;
  earsRunning = true;
}

void earsStop() {
  if (!earsRunning) return;
  i2s_stop(I2S_NUM_0);
  earsRunning = false;
}

// One gate chunk per idle pass. A chunk is 32ms and the mic's DMA holds 256ms,
// so the passes a web request eats don't lose audio, just decide it later.
void earsTick() {
  if (!earsOn || !micReady || !wavBuffer || !cameraReady ||
      WiFi.status() != WL_CONNECTED)
    return;

  // Deaf spell after our own speaker. Park the mic for the duration - what it
  // would hear is us.
  if ((int32_t)(millis() - earsMuteUntil) < 0) {
    earsStop();
    return;
  }

  if (!earsRunning) earsStart();

  static int16_t chunk[EARS_CHUNK];
  size_t got = 0;
  if (i2s_read(I2S_NUM_0, chunk, sizeof(chunk), &got, pdMS_TO_TICKS(60)) !=
          ESP_OK ||
      got < sizeof(chunk))
    return;  // short read - the rest of the chunk will be there next pass

  if (earsDiscard > 0) {
    earsDiscard--;
    return;
  }

  // DC out, then gained RMS - the same scale printMicStats() reports, so /vad
  // is tuned against numbers that are already on the log.
  int64_t sum = 0;
  for (int i = 0; i < EARS_CHUNK; i++) sum += chunk[i];
  int32_t dc = (int32_t)(sum / EARS_CHUNK);
  uint64_t sumSq = 0;
  for (int i = 0; i < EARS_CHUNK; i++) {
    int32_t v = chunk[i] - dc;
    sumSq += (uint64_t)((int64_t)v * v);
  }
  int32_t level = (int32_t)(sqrt((double)(sumSq / EARS_CHUNK)) * micGain);
  if (level > 32767) level = 32767;
  vadLevel = level;

  // Into the pre-roll ring either way - if the next chunk arms the gate, this
  // one is already part of the phrase.
  memcpy(earsRing[earsRingAt], chunk, sizeof(chunk));
  earsRingAt = (earsRingAt + 1) % EARS_RING;
  if (earsRingFilled < EARS_RING) earsRingFilled++;

  vadHot = level >= vadThreshold ? vadHot + 1 : 0;
  if (vadHot >= EARS_HOT) earsCommand();
}

// The gate armed: someone is talking to us. Finish the recording (pre-roll
// first, so the words that tripped the gate are in the clip), send it with a
// frame to /command, and do whatever comes back. Blocks for the recording and
// the round trip, the same as every other search path.
void earsCommand() {
  vadHot = 0;
  logLine("[EARS] speech (level %d, gate %d) - recording", vadLevel,
          vadThreshold);
  lcdFace(face::GAZE_CENTRE);

  int16_t *samples = (int16_t *)(wavBuffer + WAV_HEADER_SIZE);
  uint32_t started = millis();

  size_t pre = 0;
  for (int i = 0; i < earsRingFilled; i++) {
    int slot = (earsRingAt - earsRingFilled + i + EARS_RING) % EARS_RING;
    memcpy(samples + pre, earsRing[slot], EARS_CHUNK * sizeof(int16_t));
    pre += EARS_CHUNK;
  }

  bool ok = fillPcm(pre * sizeof(int16_t));
  earsStop();
  if (!ok) {
    earsMuteUntil = millis() + EARS_MUTE_MS;
    return;
  }
  finishClip(started);
  printMicStats();

  lcdFace(face::GAZE_UP);
  if (postFrame("/command", true, String(), nullptr, false) != 200) {
    earsMuteUntil = millis() + EARS_MUTE_MS;
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, lastResult)) {
    logLine("[JSON] parse failed");
    earsMuteUntil = millis() + EARS_MUTE_MS;
    return;
  }

  const char *intent = doc["intent"] | "none";
  const char *heard = doc["transcript"] | "";
  String object = doc["object"] | "";
  if (strlen(heard)) logLine("[HEARD] \"%s\" -> %s", heard, intent);

  if (!strcmp(intent, "find")) {
    presentResult(doc, true);
  } else if (!strcmp(intent, "hunt")) {
    if (object.length()) {
      target = object;
      say(String("Hunting for the ") + target);
      huntStart(false, target);
    } else {
      logLine("[EARS] hunt with no object named - ignoring");
      lcdIdle();
    }
  } else if (!strcmp(intent, "dance")) {
    doDance();
  } else if (!strcmp(intent, "stop")) {
    huntStop("told to stop");
    lcdIdle();
  } else {
    // Not a command. Room noise and passing chat land here, and going quietly
    // back to idle is the whole reason the intent exists.
    logLine("[EARS] not a command - back to listening");
    lcdIdle();
  }

  earsMuteUntil = millis() + EARS_MUTE_MS;
}

// ---------------------------------------------------------------------------
// Walk and search
//
// The strategy is the server's. The board's whole job here is: stand still,
// settle, look, ask, do as it's told. One step per loop() pass, so the web
// server gets serviced between steps and Stop still works.
// ---------------------------------------------------------------------------

// One movement command. Every move ends at home, so the next frame is taken
// from a square stance rather than mid-gait.
bool doMove(const String &action) {
  if (!legsReady) return false;

  if (action == "turn_left" || action == "tl") {
    // One gait cycle per turn command, not two: finer aim when centring on an
    // object, and a less lumbering response to the drive buttons. The sweep
    // budget in server/search.py (SWEEP_LIMIT) is sized to this - change one,
    // retune the other.
    bot.turn(1, gaitPeriodMs, LEFT);
  } else if (action == "turn_right" || action == "tr") {
    bot.turn(1, gaitPeriodMs, RIGHT);
  } else if (action == "forward" || action == "fw") {
    bot.walk(2, gaitPeriodMs, FORWARD);
  } else if (action == "bw") {
    bot.walk(2, gaitPeriodMs, BACKWARD);
  } else if (action == "home") {
    // home() below covers it
  } else if (action == "relax") {
    bot.home();
    bot.detachServos();
    lcdReinit();
    return true;
  } else {
    return false;  // arrived, give_up, or something we don't know
  }

  // Ends at home so the next frame is taken from a square stance. 300ms, not
  // the library's leisurely 500: a gait cycle ends near neutral anyway, and
  // this runs on every hunt step, so its dead time is paid a dozen times over.
  bot.home(300);

  // The servos may have sagged the LCD's supply into a reset. Put it back
  // before anyone draws on it - see lcdReinit().
  lcdReinit();
  return true;
}

// A little jig, for "do a dance". Blocks the loop like every other move -
// nobody needs a Stop button on a ten second dance. The moves come with the
// vendored library and run on the same four servos the walk does; nothing
// airborne, this body carries a camera, an LCD and a speaker.
void doDance() {
  if (!legsReady) {
    logLine("[DANCE] no legs - can't dance");
    say("I would love to, but my legs aren't working.");
    return;
  }
  if (huntActive) huntStop("dancing instead");
  earsStop();  // the servos would trip the gate mid-jig

  logLine("[DANCE] here we go");
  lcdFace(face::GAZE_HAPPY);
  say("Watch this!");

  bot.updown(2, 1200, 20);
  bot.moonwalker(2, 900, 20, LEFT);
  bot.moonwalker(2, 900, 20, RIGHT);
  bot.crusaito(2, 1000, 25, FORWARD);
  bot.flapping(2, 1000, 20, FORWARD);
  bot.swing(2, 1000, 20);
  bot.tiptoeSwing(2, 900, 20);
  bot.home(300);
  bot.detachServos();

  // Ten seconds of servo load is the longest sag the LCD ever sees.
  lcdReinit();
  lcdFace(face::GAZE_HAPPY);
  say("Ta dah!");
}

// The sweep frames only have to answer "visible, which third, roughly how
// tall" - VGA carries that as well as a bigger frame does, uploads in a
// fraction of the time and costs fewer image tokens, which is model time too.
// The one-shot find keeps XGA for the better box.
static void setFrameSize(framesize_t size) {
  sensor_t *s = esp_camera_sensor_get();
  if (s) s->set_framesize(s, size);
}

void huntStart(bool useVoice, const String &object) {
  if (!legsReady) {
    logLine("[HUNT] no legs - nothing to hunt with");
    lcdShow("no legs", "check the servos");
    return;
  }
  if (!cameraReady || WiFi.status() != WL_CONNECTED) {
    logLine("[HUNT] camera or WiFi not ready");
    return;
  }
  if (useVoice && !micReady) {
    logLine("[HUNT] no mic - name the object instead");
    return;
  }

  huntActive = true;
  huntVoice = useVoice;
  huntReset = true;  // the server starts this session's counters over
  huntWarmed = false;
  huntSteps = 0;
  huntAction = "";
  huntNextMs = millis();
  if (!useVoice) target = object;
  setFrameSize(FRAMESIZE_VGA);

  logLine("[HUNT] start%s%s", useVoice ? "" : " for ",
          useVoice ? "" : object.c_str());
  lcdFace(face::GAZE_UP);
}

void huntStop(const char *why) {
  if (!huntActive) return;
  huntActive = false;
  setFrameSize(FRAMESIZE_XGA);
  logLine("[HUNT] stopped: %s (after %d steps)", why, huntSteps);
  if (legsReady) {
    bot.home();
    bot.detachServos();
    lcdReinit();  // the walk may have reset the display - repaint the verdict
  }
}

// Stop, settle, capture, ask, act. One pass through that is one step.
void huntStep() {
  huntSteps++;

  // Only the first step carries audio. After that the server knows the object
  // name and we search on text, which is a tenth of the payload.
  bool voice = huntVoice;
  if (voice) {
    if (!recordClip()) {
      huntStop("no clip");
      return;
    }
    huntVoice = false;
  }

  lcdFace(face::GAZE_UP);

  // Send the object name on every text step, not just the first. It costs a
  // few bytes and means a server restart mid-hunt doesn't strand us.
  //
  // The warm-up frames were already taken in the settle window after the last
  // move; only a step that didn't follow a move (the first, or one after a
  // recording) still needs them.
  bool warmed = huntWarmed;
  huntWarmed = false;
  int code = postFrame("/search_step", voice, voice ? String() : target,
                       HUNT_SESSION, huntReset, !warmed);

  // A negative code is the transport giving up, not the server saying no. One
  // frame lost to a WiFi hiccup shouldn't end a hunt that's five steps in, so
  // take a fresh picture and ask again before quitting.
  if (code < 0) {
    logLine("[HUNT] transport error %d - one more try", code);
    code = postFrame("/search_step", voice, voice ? String() : target,
                     HUNT_SESSION, huntReset);
  }

  huntReset = false;
  if (code != 200) {
    huntStop("server error");
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, lastResult)) {
    logLine("[JSON] parse failed");
    huntStop("bad reply");
    return;
  }

  bool found = doc["found"] | false;
  const char *name = doc["object"] | "?";
  const char *zone = doc["zone"] | "-";
  const char *action = doc["action"] | "give_up";
  const char *heard = doc["transcript"] | "";

  if (strlen(heard)) logLine("[HEARD] \"%s\"", heard);
  if (strcmp(name, "?") != 0) target = name;
  huntAction = action;

  logLine("[HUNT] %d: %s %s -> %s (turns %d)", huntSteps,
          found ? "saw it" : "nothing", zone, action, (int)(doc["turns"] | 0));

  // Only the two terminal actions speak. A sweep is a dozen steps and a running
  // commentary on each one would take longer than the hunt does, on top of
  // stalling the loop every step - the eyes already say which way he's turning.
  if (!strcmp(action, "arrived")) {
    lcdFace(face::GAZE_HAPPY);
    huntStop("arrived");
    say(String("Found it! The ") + target + " is right here.");
    return;
  }
  if (!strcmp(action, "give_up")) {
    lcdFace(face::GAZE_SAD);
    huntStop("gave up");
    say(String("I give up. I can't find the ") + target + " anywhere.");
    return;
  }

  // The eyes lead the legs: they point where he's about to turn, and the screen
  // stays that way while he walks, since loop() doesn't come back round until
  // the move is finished. Crossed over like face::fromZone - the screen faces
  // the viewer, so Otto turning to HIS left shows as pupils on the viewer's
  // right.
  face::Gaze gaze = face::GAZE_CENTRE;
  if (!strcmp(action, "turn_left")) {
    gaze = face::GAZE_RIGHT;
  } else if (!strcmp(action, "turn_right")) {
    gaze = face::GAZE_LEFT;
  }
  lcdFace(gaze);

  if (!doMove(action)) {
    huntStop("unknown action");
    return;
  }

  // Let the body stop swaying before the next frame goes anywhere near the
  // camera - a blurry frame wastes a call and gets you a bad box - but run
  // the exposure warm-up inside that window rather than stacking it on after.
  // The settle clock starts when the move ends, and the discards eat into it
  // instead of adding to it.
  uint32_t moveEnd = millis();
  warmFrames();
  huntWarmed = true;
  huntNextMs = moveEnd + settleMs;
}

void handleRoot() {
  web.send_P(200, "text/html", HTML_PAGE);
}

// Live view - a fresh frame, nothing to do with the last search.
void handleJpg() {
  if (!cameraReady) {
    web.send(503, "text/plain", "camera not initialised");
    return;
  }
  camera_fb_t *fb = esp_camera_fb_get();
  if (!fb) {
    web.send(500, "text/plain", "capture failed");
    return;
  }
  web.sendHeader("Cache-Control", "no-store");
  web.setContentLength(fb->len);
  web.send(200, "image/jpeg", "");
  web.sendContent((const char *)fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

// The exact frame the last search used, so the box lines up.
void handleLast() {
  if (!lastFrame || !lastFrameLen) {
    web.send(404, "text/plain", "no frame yet - hit Find first");
    return;
  }
  web.sendHeader("Cache-Control", "no-store");
  web.setContentLength(lastFrameLen);
  web.send(200, "image/jpeg", "");
  web.sendContent((const char *)lastFrame, lastFrameLen);
}

// What the board actually heard. If a transcript looks wrong, play this back
// before blaming the model.
void handleLastWav() {
  if (!haveClip || !wavBuffer) {
    web.send(404, "text/plain", "no clip yet - hit Ask first");
    return;
  }
  web.sendHeader("Cache-Control", "no-store");
  web.setContentLength(WAV_BYTES);
  web.send(200, "audio/wav", "");
  web.sendContent((const char *)wavBuffer, WAV_BYTES);
}

// The rolling log as plain text, oldest first. The page polls this, which is
// what lets you watch a search without a serial cable.
void handleLog() {
  uint32_t start = logCount > LOG_LINES ? logCount - LOG_LINES : 0;

  String out;
  out.reserve((logCount - start) * 48);
  for (uint32_t i = start; i < logCount; i++) {
    out += logRing[i % LOG_LINES];
    out += '\n';
  }

  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "text/plain", out);
}

static bool boardReady() {
  if (cameraReady && WiFi.status() == WL_CONNECTED) return true;
  web.send(503, "application/json",
           "{\"found\":false,\"detail\":\"camera or WiFi not ready\"}");
  return false;
}

void handleFind() {
  if (!boardReady()) return;

  if (web.hasArg("object")) {
    String requested = web.arg("object");
    requested.trim();
    if (requested.length() > 0) target = requested;
  }

  runSearch(false, target);  // blocks for the round trip, a few seconds
  web.send(200, "application/json",
           lastResult.length() ? lastResult
                               : "{\"found\":false,\"detail\":\"no result\"}");
}

void handleListen() {
  if (!boardReady()) return;

  runSearch(true, String());  // 3s of recording, then the round trip
  web.send(200, "application/json",
           lastResult.length() ? lastResult
                               : "{\"found\":false,\"detail\":\"no result\"}");
}

// Where the hunt is up to. The page polls this alongside the log. During a
// hunt the board is busy walking or waiting on the model, so replies come in
// bursts between steps rather than on the beat.
void handleStatus() {
  String out = "{\"hunting\":";
  out += huntActive ? "true" : "false";
  out += ",\"legs\":";
  out += legsReady ? "true" : "false";
  out += ",\"ears\":";
  out += earsOn ? "true" : "false";
  out += ",\"steps\":" + String(huntSteps);
  out += ",\"object\":\"" + target + "\"";
  out += ",\"action\":\"" + huntAction + "\"}";

  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", out);
}

// Starts a hunt and returns immediately - the loop runs out of loop(), so the
// page stays responsive and Stop lands between steps. With an object arg it
// searches on text; without one it records first and asks what you said.
void handleHunt() {
  if (!boardReady()) return;

  String what = web.arg("object");
  what.trim();
  huntStart(what.length() == 0, what);

  handleStatus();
}

void handleStop() {
  huntStop("asked to stop");
  handleStatus();
}

// Hands-free listening on and off. Bare /ears toggles; /ears?on=1 or ?on=0
// sets it outright, so a script can't accidentally flip it the wrong way.
void handleEars() {
  if (web.hasArg("on"))
    earsOn = web.arg("on") == "1";
  else
    earsOn = !earsOn;
  if (!earsOn) earsStop();
  logLine("[EARS] %s", earsOn ? "on - listening for commands" : "off");
  handleStatus();
}

// Speaker check from the dashboard. Bare /speak says hello; /speak?text=...
// says anything else. The phrase still comes from the server's /say, so this
// tests the whole chain: WiFi, server, synthesis, DAC, speaker.
void handleSpeak() {
  if (!speakerReady) {
    web.send(503, "application/json", "{\"detail\":\"no speaker\"}");
    return;
  }
  String what = web.arg("text");
  what.trim();
  if (!what.length()) what = "Hello!";
  logLine("[SPK] dashboard asked for \"%s\"", what.c_str());
  say(what);
  web.send(200, "application/json", "{\"ok\":true}");
}

// Manual driving, for lining Otto up before a hunt or getting him off a rug.
void handleMove() {
  if (!legsReady) {
    web.send(503, "application/json", "{\"detail\":\"no legs\"}");
    return;
  }
  if (huntActive) huntStop("driving by hand");

  String action = web.arg("a");
  if (!doMove(action)) {
    web.send(400, "application/json", "{\"detail\":\"unknown move\"}");
    return;
  }
  logLine("[LEGS] %s", action.c_str());
  web.send(200, "application/json", "{\"ok\":true}");
}
