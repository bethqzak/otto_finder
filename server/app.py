"""Object finder server — the HTTP layer the board talks to.

This module is only plumbing: it accepts multipart uploads and hands back JSON.
The actual work lives next door —

    locate.py   the model call, coordinate conversion, annotation, logging
    search.py   the hunt strategy and all its tunables
    say.py      text to speech

Four endpoints the board uses, in the order you'd meet them:

    POST /locate       one frame in, one box out. The core round trip
    POST /command      hands-free speech in, an intent out
    POST /search_step  one step of a hunt: locate, then say what to do about it
    GET  /say          raw PCM for a phrase, for the board to push at its DAC

Run it from this directory (cd server first!), in PowerShell:

    .\\.venv\\Scripts\\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8000

or in Command Prompt:

    .venv\\Scripts\\python.exe -m uvicorn app:app --host 0.0.0.0 --port 8000

--host 0.0.0.0 matters. Bound to localhost the board can't reach it.
"""

from __future__ import annotations

import json
import subprocess
from typing import Annotated, Any

import httpx
from fastapi import FastAPI, File, Form, HTTPException, UploadFile
from fastapi.responses import HTMLResponse, Response
from fastapi.staticfiles import StaticFiles

import say
import search
from locate import CAPTURES_DIR, DEFAULT_MODEL, LOG_PATH, SWEEP_MODEL, locate

app = FastAPI(title="Object finder", version="0.6")

# The annotated frames, served as-is. The page below links straight into here.
CAPTURES_DIR.mkdir(parents=True, exist_ok=True)
app.mount("/captures", StaticFiles(directory=CAPTURES_DIR), name="captures")


@app.get("/health")
async def health() -> dict[str, str]:
    """Cheap reachability check. Hit this from the board before debugging POSTs."""
    return {"status": "ok"}


@app.get("/latest")
async def latest() -> dict[str, Any]:
    """The last logged request, straight off the tail of requests.jsonl.

    The page polls this once a second and re-renders when `time` changes.
    Reading the file rather than keeping state in memory means the page keeps
    working across server restarts, and one extra disk read a second is free.
    """
    if not LOG_PATH.is_file():
        return {"time": None}
    with LOG_PATH.open("rb") as handle:
        handle.seek(0, 2)
        # A log line is a couple of hundred bytes; 8K of tail is plenty.
        handle.seek(max(0, handle.tell() - 8192))
        lines = handle.read().splitlines()
    for raw in reversed(lines):
        if raw.strip():
            return json.loads(raw)
    return {"time": None}


@app.get("/", response_class=HTMLResponse)
async def index() -> str:
    """Live view of the newest capture. Open this while the board is hunting."""
    return PAGE


@app.post("/locate")
async def locate_endpoint(
    image: Annotated[UploadFile, File(description="JPEG frame")],
    audio: Annotated[UploadFile | None, File(description="WAV, 16kHz mono")] = None,
    object_name: Annotated[str | None, Form(alias="object")] = None,
    model: Annotated[str, Form()] = DEFAULT_MODEL,
) -> dict[str, Any]:
    """Frame in, box out. Audio wins if both it and an object name are sent."""
    image_bytes = await image.read()
    if not image_bytes:
        raise HTTPException(status_code=400, detail="empty image")

    audio_bytes = await audio.read() if audio is not None else None
    if not audio_bytes and not object_name:
        raise HTTPException(
            status_code=400, detail="need either an 'audio' file or an 'object' field"
        )

    result = run_locate(
        image_bytes,
        object_name=object_name,
        audio_bytes=audio_bytes or None,
        model=model,
        save_prefix="board",
    )

    line = (
        f"[LOCATE] {result.get('object')!r} found={result.get('found')} "
        f"zone={result.get('zone')} {result.get('latency_ms')}ms"
    )
    if result.get("transcript"):
        line += f" heard={result['transcript']!r}"
    if result.get("box_2d"):
        line += f" box={result['box_2d']}"
    print(line)
    return result


@app.post("/search_step")
async def search_step_endpoint(
    image: Annotated[UploadFile, File(description="JPEG frame, taken standing still")],
    audio: Annotated[UploadFile | None, File(description="WAV, first frame only")] = None,
    object_name: Annotated[str | None, Form(alias="object")] = None,
    session: Annotated[str, Form()] = "default",
    reset: Annotated[bool, Form()] = False,
    model: Annotated[str | None, Form()] = None,
) -> dict[str, Any]:
    """One step of a hunt: locate, then say what to do about it.

    Transcribe once, then search on text. Send the WAV on the first frame and
    the server remembers the object name for every frame after it, so a dozen
    sweep frames cost one image each instead of an image and three seconds of
    audio each.
    """
    image_bytes = await image.read()
    if not image_bytes:
        raise HTTPException(status_code=400, detail="empty image")

    state = search.new_session(session) if reset else search.get_session(session)

    audio_bytes = await audio.read() if audio is not None else None
    # The board's own name for the target beats a stale one from an earlier hunt.
    if object_name:
        state["object"] = object_name
    if not audio_bytes and not state["object"]:
        raise HTTPException(
            status_code=400,
            detail="first step needs an 'audio' file or an 'object' field",
        )

    result = run_locate(
        image_bytes,
        # Audio wins; on later frames we pass the name we transcribed earlier.
        object_name=None if audio_bytes else state["object"],
        audio_bytes=audio_bytes or None,
        # Only the audio step needs the full model. The text-only sweep frames
        # default to the lite one, unless the client names a model itself.
        model=model or (DEFAULT_MODEL if audio_bytes else SWEEP_MODEL),
        save_prefix=f"hunt-{session}",
    )

    # Whatever the model heard is the target from here on.
    if audio_bytes and result.get("object"):
        state["object"] = result["object"]

    action = search.decide(result, state)
    result["action"] = action
    result["session"] = session
    result["turns"] = state["turns"]
    result["steps"] = state["steps"]
    result["calls"] = state["calls"]

    line = (
        f"[STEP {state['calls']:2d}] {session} {state['object']!r} "
        f"found={result.get('found')} zone={result.get('zone')} "
        f"-> {action} (turns={state['turns']} steps={state['steps']}) "
        f"{result.get('latency_ms')}ms"
    )
    if result.get("transcript"):
        line += f" heard={result['transcript']!r}"
    print(line)
    return result


@app.post("/command")
async def command_endpoint(
    image: Annotated[UploadFile, File(description="JPEG frame")],
    audio: Annotated[UploadFile, File(description="WAV, 16kHz mono")],
    model: Annotated[str, Form()] = DEFAULT_MODEL,
) -> dict[str, Any]:
    """Hands-free speech in, intent out.

    The board's VAD heard something and doesn't know what. One model call
    transcribes it, names the intent (find / hunt / dance / stop / none) and,
    only when it's a find, locates the object in the frame. The board acts on
    the intent; "none" is the normal case for room noise and passing chat, and
    costs nothing but the call.
    """
    image_bytes = await image.read()
    if not image_bytes:
        raise HTTPException(status_code=400, detail="empty image")

    audio_bytes = await audio.read()
    if not audio_bytes:
        raise HTTPException(status_code=400, detail="empty audio")

    result = run_locate(
        image_bytes,
        audio_bytes=audio_bytes,
        model=model,
        save_prefix="cmd",
        command=True,
    )

    line = (
        f"[CMD] intent={result.get('intent')!r} object={result.get('object')!r} "
        f"found={result.get('found')} {result.get('latency_ms')}ms"
    )
    if result.get("transcript"):
        line += f" heard={result['transcript']!r}"
    print(line)
    return result


@app.get("/say")
async def say_endpoint(
    text: str,
    rate: int = 0,
    pitch: float = say.PITCH,
    wav: bool = False,
) -> Response:
    """Raw 16kHz mono 16-bit PCM for `text`, for the board to push at its DAC.

    PCM rather than WAV because the board streams the body straight into
    i2s_write and a header is only something to skip. Pass `wav=true` to get a
    playable file instead, which is how you audition a phrase from a browser -
    also the way to tune `pitch` (1.0 = plain Hazel, higher = smaller robot)
    before changing the default in say.py.

    Content-Length is the byte count, so the board knows exactly how much to
    read without needing chunked parsing.
    """
    try:
        pcm = say.synthesise(text, rate=rate, pitch=pitch)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc
    except subprocess.TimeoutExpired as exc:
        raise HTTPException(status_code=504, detail="SAPI timed out") from exc
    except RuntimeError as exc:
        raise HTTPException(status_code=502, detail=str(exc)) from exc

    print(f"[SAY] {text!r} -> {len(pcm)} bytes, {say.duration_ms(pcm)}ms")

    if wav:
        return Response(content=say.to_wav(pcm), media_type="audio/wav")
    return Response(content=pcm, media_type="application/octet-stream")


# Captures are saved already uprighted and annotated, so the page just shows
# them. Polling beats a push channel here: it is a page-load's worth of code,
# and it survives server restarts without either side noticing.
PAGE = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Object finder — live</title>
<style>
  body { margin: 0; padding: 1.5rem; background: #14151a; color: #e8e8ea;
         font: 15px/1.5 system-ui, sans-serif; }
  h1 { margin: 0 0 1rem; font-size: 1.1rem; font-weight: 600; color: #9aa0ab; }
  img { max-width: min(90vw, 640px); border-radius: 6px; display: block; }
  img.stale { opacity: 0.35; }
  #status { margin: 0.8rem 0 0; }
  #detail { color: #9aa0ab; }
  .found  { color: #6fd08c; }
  .missed { color: #e0708a; }
</style>
</head>
<body>
<h1>Object finder — latest capture</h1>
<img id="frame" alt="latest capture" hidden>
<p id="status">Waiting for the first request&hellip;</p>
<p id="detail"></p>
<script>
let lastTime = null;

function render(entry) {
  const frame = document.getElementById("frame");
  const status = document.getElementById("status");
  const detail = document.getElementById("detail");

  const object = entry.object || entry.requested || "?";
  if (entry.found && entry.capture) {
    // The log stores the server-side path; the filename is all the URL needs.
    const name = entry.capture.split(/[\\\\/]/).pop();
    frame.src = "/captures/" + encodeURIComponent(name) + "?t=" +
                encodeURIComponent(entry.time);
    frame.hidden = false;
    frame.classList.remove("stale");
    status.innerHTML = `<span class="found">Found</span> &ldquo;${object}&rdquo;` +
                       ` &mdash; ${entry.zone}, ${entry.confidence} confidence`;
  } else {
    // Keep the previous frame on screen, dimmed, so a missed sweep step
    // doesn't blank the page mid-hunt.
    frame.classList.add("stale");
    status.innerHTML = `<span class="missed">Not found</span>: &ldquo;${object}&rdquo;`;
  }

  let extra = `${entry.latency_ms} ms &middot; ${entry.time}`;
  if (entry.transcript) extra = `heard &ldquo;${entry.transcript}&rdquo; &middot; ` + extra;
  detail.innerHTML = extra;
}

async function poll() {
  try {
    const entry = await (await fetch("/latest")).json();
    if (entry.time && entry.time !== lastTime) {
      lastTime = entry.time;
      render(entry);
    }
  } catch (err) {
    // Server restarting; keep polling and the page catches up by itself.
  }
  setTimeout(poll, 1000);
}
poll();
</script>
</body>
</html>"""


def run_locate(image_bytes: bytes, **kwargs: Any) -> dict[str, Any]:
    """locate() with the model's failure modes turned into HTTP status codes."""
    try:
        return locate(image_bytes, **kwargs)
    except (RuntimeError, ValueError) as exc:
        # Bad JSON back from the model, or a missing API key.
        raise HTTPException(status_code=502, detail=str(exc)) from exc
    except httpx.HTTPError as exc:
        raise HTTPException(status_code=504, detail=f"OpenRouter: {exc}") from exc
