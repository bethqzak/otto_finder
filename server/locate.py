"""Object finder — the model call.

Send an image and an object name to Gemini via OpenRouter, get back a bounding
box. Saves an annotated copy of the frame and appends a line to the request log.

    python locate.py photo.jpg "coffee mug"

The audio path reuses everything below except the content blocks.
"""

from __future__ import annotations

import argparse
import base64
import io
import json
import os
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx
from PIL import Image, ImageDraw

OPENROUTER_URL = "https://openrouter.ai/api/v1/chat/completions"
DEFAULT_MODEL = "google/gemini-2.5-flash"
# For the sweep steps of a hunt. "Is it visible and which third" is a far
# simpler question than the transcribe-and-locate first step, and the lite
# model answers it seconds faster.
SWEEP_MODEL = "google/gemini-2.5-flash-lite"
# Under the board's own 30s timeout, deliberately. If OpenRouter stalls we want
# the server to give up first and hand the board a 504 it can log, rather than
# have the board walk away from a request that's still running.
TIMEOUT_S = 25.0

# One pooled connection to OpenRouter, instead of a fresh TCP + TLS handshake
# on every call. A hunt makes a dozen calls in a row, all to the same host.
CLIENT = httpx.Client(timeout=TIMEOUT_S)

CAPTURES_DIR = Path(__file__).parent / "captures"
LOG_PATH = CAPTURES_DIR / "requests.jsonl"

# The camera is mounted on its side, so frames arrive rotated 90° clockwise.
# Upright them here, before the model sees them - then box_2d, zone and the
# annotated capture all come back in upright coordinates and the board's
# left/right decisions match the room, and the saved captures (which the web
# page shows) are upright too. Set to 0 if the camera is ever remounted level.
ROTATE_QUARTER_TURNS = 1  # anticlockwise

PROMPT_TEXT = """The audio contains a request like "where is the [object]".
1. Transcribe the audio and identify the requested object.
2. Locate that object in the image.
Respond with ONLY this JSON, no markdown fences:
{"transcript": "...", "object": "...", "found": true, "box_2d": [ymin, xmin, ymax, xmax], "confidence": "high|medium|low"}
box_2d uses coordinates normalised to 0-1000.
If the object isn't visible, set found to false and box_2d to null."""

# Hands-free commands. One call transcribes, classifies and - only when the
# intent turns out to be a find - locates, so a dance request doesn't pay for
# a box it doesn't want.
PROMPT_COMMAND = """The audio is a spoken request to a small robot that can find objects, walk to them, and dance.
1. Transcribe the audio.
2. Classify the intent:
   - "find": point out an object from where it stands ("where is the pen", "where's my mug", "can you see my keys")
   - "hunt": walk around looking for the object ("find me a pen", "hunt down the pen", "go find my mug", "go get the ball")
   - "dance": do a dance ("do a dance", "dance for me", "show me your moves")
   - "stop": stop moving ("stop", "stand still")
   - "none": silence, noise, music, or speech that isn't one of these commands
3. Only if the intent is "find": locate the object in the image.
Respond with ONLY this JSON, no markdown fences:
{"transcript": "...", "intent": "find|hunt|dance|stop|none", "object": "...", "found": true, "box_2d": [ymin, xmin, ymax, xmax], "confidence": "high|medium|low"}
box_2d uses coordinates normalised to 0-1000.
Set "object" to null unless the intent is "find" or "hunt".
If the intent is not "find", or the object isn't visible in the image, set found to false and box_2d to null."""

PROMPT_OBJECT = """Locate the "{object}" in the image.
Respond with ONLY this JSON, no markdown fences:
{{"transcript": null, "object": "{object}", "found": true, "box_2d": [ymin, xmin, ymax, xmax], "confidence": "high|medium|low"}}
box_2d uses coordinates normalised to 0-1000.
If the object isn't visible, set found to false and box_2d to null."""


def api_key() -> str:
    """Environment first, then a gitignored .env beside this file."""
    key = os.environ.get("OPENROUTER_API_KEY")
    if key:
        return key

    env_path = Path(__file__).parent / ".env"
    if env_path.is_file():
        for line in env_path.read_text(encoding="utf-8").splitlines():
            name, _, value = line.partition("=")
            if name.strip() == "OPENROUTER_API_KEY":
                return value.strip().strip("\"'")

    raise RuntimeError("OPENROUTER_API_KEY is not set (environment or server/.env)")


def build_messages(
    image_b64: str,
    object_name: str | None = None,
    audio_b64: str | None = None,
    command: bool = False,
) -> list[dict[str, Any]]:
    """Build the OpenRouter message list. Audio first, then image, then prompt."""
    if not object_name and not audio_b64:
        raise ValueError("need either an object name or audio")

    content: list[dict[str, Any]] = []
    if audio_b64:
        content.append(
            {"type": "input_audio", "input_audio": {"data": audio_b64, "format": "wav"}}
        )
    content.append(
        {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{image_b64}"}}
    )
    if audio_b64:
        prompt = PROMPT_COMMAND if command else PROMPT_TEXT
    else:
        prompt = PROMPT_OBJECT.format(object=object_name)
    content.append({"type": "text", "text": prompt})

    return [{"role": "user", "content": content}]


def strip_fences(text: str) -> str:
    """Models add markdown fences despite instructions. Take them off."""
    text = text.strip()
    if not text.startswith("```"):
        return text
    lines = text.splitlines()
    lines = lines[1:]  # drop the opening fence (and any language tag)
    if lines and lines[-1].strip().startswith("```"):
        lines = lines[:-1]
    return "\n".join(lines).strip()


def call_openrouter(
    messages: list[dict[str, Any]], model: str = DEFAULT_MODEL
) -> dict[str, Any]:
    """One call does everything. Returns the parsed JSON from the model."""
    response = CLIENT.post(
        OPENROUTER_URL,
        headers={
            "Authorization": f"Bearer {api_key()}",
            "Content-Type": "application/json",
        },
        # Gemini 2.5 thinks by default and OpenRouter passes that through.
        # Locating an object in a frame doesn't need a chain of thought, and
        # turning it off is seconds per call.
        json={"model": model, "messages": messages, "reasoning": {"enabled": False}},
    )
    response.raise_for_status()
    body = response.json()

    if "choices" not in body:
        raise RuntimeError(f"unexpected OpenRouter response: {json.dumps(body)[:400]}")

    raw = body["choices"][0]["message"]["content"]
    try:
        return json.loads(strip_fences(raw))
    except json.JSONDecodeError as exc:
        raise RuntimeError(f"model did not return JSON: {raw[:400]}") from exc


def to_pixels(box_2d: list[int], width: int, height: int) -> dict[str, int]:
    """Gemini gives [ymin, xmin, ymax, xmax] normalised to 0-1000."""
    ymin, xmin, ymax, xmax = box_2d
    return {
        "xmin": round(xmin / 1000 * width),
        "ymin": round(ymin / 1000 * height),
        "xmax": round(xmax / 1000 * width),
        "ymax": round(ymax / 1000 * height),
    }


def zone_for(pixels: dict[str, int], width: int) -> str:
    """Left, centre or right, from the box centre. Keeps the board logic trivial."""
    centre_x = (pixels["xmin"] + pixels["xmax"]) / 2
    if centre_x < width / 3:
        return "left"
    if centre_x > width * 2 / 3:
        return "right"
    return "centre"


def annotate(image: Image.Image, pixels: dict[str, int], label: str) -> Image.Image:
    """Draw the box on a copy of the frame."""
    annotated = image.convert("RGB")
    draw = ImageDraw.Draw(annotated)
    box = (pixels["xmin"], pixels["ymin"], pixels["xmax"], pixels["ymax"])
    draw.rectangle(box, outline=(255, 40, 90), width=4)
    text_y = max(0, pixels["ymin"] - 14)
    draw.text((pixels["xmin"] + 2, text_y), label, fill=(255, 40, 90))
    return annotated


def log_request(entry: dict[str, Any]) -> None:
    """Console plus JSONL. Debugging aid and demo evidence."""
    CAPTURES_DIR.mkdir(parents=True, exist_ok=True)
    with LOG_PATH.open("a", encoding="utf-8") as handle:
        handle.write(json.dumps(entry) + "\n")


def locate(
    image_bytes: bytes,
    object_name: str | None = None,
    audio_bytes: bytes | None = None,
    model: str = DEFAULT_MODEL,
    save_prefix: str = "capture",
    command: bool = False,
) -> dict[str, Any]:
    """Full round trip: call the model, convert coordinates, save, log."""
    image = Image.open(io.BytesIO(image_bytes))
    if ROTATE_QUARTER_TURNS:
        for _ in range(ROTATE_QUARTER_TURNS):
            image = image.transpose(Image.Transpose.ROTATE_90)
        # Re-encode so the model receives the uprighted frame, not the original.
        buffer = io.BytesIO()
        image.convert("RGB").save(buffer, "JPEG", quality=90)
        image_bytes = buffer.getvalue()
    width, height = image.size

    messages = build_messages(
        base64.b64encode(image_bytes).decode(),
        object_name=object_name,
        audio_b64=base64.b64encode(audio_bytes).decode() if audio_bytes else None,
        command=command,
    )

    started = time.monotonic()
    result = call_openrouter(messages, model=model)
    latency_ms = round((time.monotonic() - started) * 1000)

    result["frame_size"] = [width, height]
    result["latency_ms"] = latency_ms
    result["pixels"] = None
    result["zone"] = None
    result["capture"] = None

    if result.get("found") and result.get("box_2d"):
        pixels = to_pixels(result["box_2d"], width, height)
        result["pixels"] = pixels
        result["zone"] = zone_for(pixels, width)

        stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
        out_path = CAPTURES_DIR / f"{save_prefix}-{stamp}.jpg"
        CAPTURES_DIR.mkdir(parents=True, exist_ok=True)
        label = f"{result.get('object', '?')} ({result.get('confidence', '?')})"
        annotate(image, pixels, label).save(out_path, "JPEG", quality=90)
        result["capture"] = str(out_path)

    log_request(
        {
            "time": datetime.now(timezone.utc).isoformat(),
            "requested": object_name,
            "intent": result.get("intent"),
            "transcript": result.get("transcript"),
            "object": result.get("object"),
            "found": result.get("found"),
            "confidence": result.get("confidence"),
            "box_2d": result.get("box_2d"),
            "pixels": result["pixels"],
            "zone": result["zone"],
            "latency_ms": latency_ms,
            "capture": result["capture"],
        }
    )
    return result


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Find an object in a photo, named as text or spoken in a WAV."
    )
    parser.add_argument("image", help="path to a JPEG or PNG")
    parser.add_argument(
        "object", nargs="?", help='what to look for, e.g. "coffee mug"'
    )
    parser.add_argument(
        "--audio", help="path to a WAV saying what to look for (instead of object)"
    )
    parser.add_argument("--model", default=DEFAULT_MODEL)
    args = parser.parse_args()

    if not args.object and not args.audio:
        parser.error("give an object name or --audio")
    if args.object and args.audio:
        parser.error("give an object name or --audio, not both")

    image_path = Path(args.image)
    if not image_path.is_file():
        print(f"no such image: {image_path}", file=sys.stderr)
        return 1

    audio_bytes = None
    if args.audio:
        audio_path = Path(args.audio)
        if not audio_path.is_file():
            print(f"no such audio: {audio_path}", file=sys.stderr)
            return 1
        audio_bytes = audio_path.read_bytes()

    try:
        result = locate(
            image_path.read_bytes(),
            object_name=args.object,
            audio_bytes=audio_bytes,
            model=args.model,
            save_prefix=image_path.stem,
        )
    except (RuntimeError, httpx.HTTPError) as exc:
        print(f"failed: {exc}", file=sys.stderr)
        return 1

    print(json.dumps(result, indent=2))
    if result.get("transcript"):
        print(f"\nheard: \"{result['transcript']}\"")
    if result.get("found"):
        print(f"\n{result['object']} is to the {result['zone']} -> {result['capture']}")
    else:
        wanted = result.get("object") or args.object or "that"
        print(f"\ncouldn't see a {wanted} in that frame")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
