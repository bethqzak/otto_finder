# On-device AI with SenseCraft

The finder does its thinking in the cloud: every frame leaves the board and a
server asks Gemini about it. Seeed's **SenseCraft AI** is the opposite
experiment — a vision model running *on the XIAO itself*, no server, no API
key, no code. You deploy a model from the browser and watch the board classify
what its camera sees, live.

It makes a good side-quest: fifteen minutes, nothing to install, and you end
up with a feel for what a $15 microcontroller can and can't recognise on its
own.

## Try it

1. Open the [SenseCraft AI workspace for the XIAO ESP32S3
   Sense](https://sensecraft.seeed.cc/ai/device/local/32) in **Chrome or
   Edge** — it talks to the board over WebSerial, which Firefox and Safari
   don't support.
2. Plug the XIAO in over USB and click **Connect**, picking its COM port.
3. Choose a model — **Gesture Detection** (rock, paper, scissors) is a fun
   first one — and deploy it.
4. Hold a hand up to the camera. The **Preview** pane draws boxes with a
   label and confidence score, and the **Device Logger** streams the raw
   detections.

<img src="docs/sensecraft.png" alt="SenseCraft AI workspace: a connected XIAO ESP32S3 Sense running the rock-paper-scissors gesture model, boxing a hand as 'Scissors: 37'" width="720">

From there the workspace lets you swap models from the library, tune the
confidence threshold, and route detections out over serial, GPIO or MQTT —
enough to trigger your own hardware from a detection without writing any
inference code.

## Getting back to the finder

Deploying a SenseCraft model **flashes its own firmware onto the board**,
replacing whatever sketch was there. To return, just upload `OttoFinder` (or
any example) from the Arduino IDE again — nothing is lost beyond the sketch.
