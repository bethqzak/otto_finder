# Object finder — server

The brain. The board captures and moves; everything else happens here.

See the [top-level README](../README.md) for the whole system. This file covers
the server on its own.

## Setup

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
$env:OPENROUTER_API_KEY = "sk-or-..."
.\.venv\Scripts\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8000
```

`--host 0.0.0.0` matters. Bound to localhost, the board cannot reach it.

The key is read from the environment first, then from a gitignored `.env` beside
these files. Never hardcode it.

## Files

| File | Does |
|---|---|
| `app.py` | FastAPI endpoints, and the live-captures page at `/` |
| `locate.py` | The model call, coordinate conversion, annotation, logging. Also a standalone CLI |
| `search.py` | Hunt strategy. Every tunable is at the top |
| `say.py` | Text to speech. Edge neural voice, Windows SAPI fallback |

## Try it without any hardware

`locate.py` is a CLI as well as a module, which is how the vision half was
proven before any firmware existed:

```powershell
.\.venv\Scripts\python.exe locate.py photo.jpg "coffee mug"
.\.venv\Scripts\python.exe locate.py photo.jpg --audio clip.wav
```

It prints the parsed JSON and writes an annotated copy of the frame to
`captures/`. Every request also appends a line to `captures/requests.jsonl` —
transcript, object, box, zone, latency. That log is the debugging trail.

Audition a phrase the same way:

```powershell
.\.venv\Scripts\python.exe say.py "found the coffee mug" out.wav
```

Or in a browser, which is how you tune the pitch before changing the default in
`say.py`: `http://localhost:8000/say?text=hello&wav=true&pitch=1.3`

## Endpoints

| Route | Purpose |
|---|---|
| `GET /` | Live view of the newest capture, polling once a second |
| `GET /health` | Reachability check. The board hits this at boot |
| `GET /latest` | The last logged request, off the tail of `requests.jsonl` |
| `POST /locate` | Frame in, box out. Audio wins if both audio and a name are sent |
| `POST /command` | Hands-free speech in, intent out (find / hunt / dance / stop / none) |
| `POST /search_step` | One step of a hunt: locate, then decide the next move |
| `GET /say` | Raw 16kHz mono PCM for a phrase. `wav=true` for a playable file |

## What comes back

```json
{
  "transcript": null,
  "object": "coffee mug",
  "found": true,
  "box_2d": [250, 500, 750, 900],
  "confidence": "high",
  "frame_size": [800, 600],
  "pixels": {"xmin": 400, "ymin": 150, "xmax": 720, "ymax": 450},
  "zone": "right",
  "latency_ms": 3100,
  "capture": "captures/photo-20260730-142201.jpg"
}
```

`box_2d` is Gemini's own format — `[ymin, xmin, ymax, xmax]` normalised to
0–1000. `pixels` is that converted against the real frame size. `zone` is left,
centre or right, computed from the box centre, and it is the one field the
firmware actually acts on.

If the object isn't visible, `found` is false and everything downstream is null.
Gemini does occasionally invent a box for something that isn't there, so check
`confidence` and look at the saved capture. Don't trust `low`.

`/search_step` adds `action` (`turn_left`, `turn_right`, `forward`, `arrived`,
`give_up`) plus the session's counters. `/command` adds `intent`.

## Things worth knowing

- **Frames arrive rotated.** The camera is mounted on its side, so `locate.py`
  turns each frame a quarter turn anticlockwise *before* the model sees it —
  which is why the box, the zone and the saved captures all come back upright.
  `ROTATE_QUARTER_TURNS = 0` if you ever mount the camera level.
- **Reasoning is disabled** in the API call. Gemini 2.5 thinks by default and
  OpenRouter passes that through; locating an object doesn't need a chain of
  thought, and turning it off saves seconds per call.
- **Sweep steps use the lite model.** "Is it visible and which third" is a much
  simpler question than transcribe-and-locate, so hunts default to
  `gemini-2.5-flash-lite` while one-shot finds keep the full model.
- **The OpenRouter timeout is 25s, deliberately under the board's 30s.** If
  OpenRouter stalls, the server gives up first and hands the board a 504 it can
  log, rather than leaving the board to walk away from a live request.
- **Sessions are in memory.** Restarting uvicorn forgets every hunt in progress,
  which is fine — the board re-sends the object name on every step.
