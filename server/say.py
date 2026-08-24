"""Text to speech.

Synthesises a phrase and returns raw PCM the board can push straight at its
I2S DAC: 16kHz, 16-bit signed little-endian, mono. Same format as the mic
records in, so nothing needs resampling at either end.

Two engines, best first:

- Microsoft Edge's neural TTS (edge-tts), which sounds like a person rather
  than a speak-and-spell. Free and keyless, but it is a web service, so it
  needs the internet up.
- Windows SAPI through System.Speech as the fallback: already on the machine,
  works offline, costs nothing. One Edge failure benches Edge for a minute so
  a dead network costs one timeout, not one per phrase.

Either way the audio is pitch-shifted up afterwards into something the right
size for a 12cm robot (see PITCH) and cached, so a repeated phrase is a file
read no matter which engine said it first.

Runtime synthesis rather than phrases baked into the firmware, because the
product is open vocabulary — "found the coffee mug" can't be a fixed clip when
the object is whatever you happened to say. Fixed clips still make sense for
the failures the server can't be asked about, like "no wifi"; those belong in
flash, not here.

    python say.py "found the coffee mug" out.wav
"""

from __future__ import annotations

import array
import asyncio
import concurrent.futures
import hashlib
import io
import math
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

# Optional: only the SAPI fallback works without the server venv.
try:
    import av
    import edge_tts
except ImportError:
    av = edge_tts = None

# Beth and Otto are in Australia; SAPI never was.
EDGE_VOICE = "en-AU-NatashaNeural"

# Long enough for the websocket dance on a slow day, short enough that Otto
# standing silent mid-hunt doesn't read as crashed.
EDGE_TIMEOUT_S = 8

# After a failure, how long SAPI covers before Edge gets another try.
EDGE_RETRY_S = 60

# en-GB, which sits closer to the project's Australian spelling than the two US
# voices Windows ships. Falls back to whatever SAPI's default is if absent.
PREFERRED_VOICE = "Microsoft Hazel Desktop"

# Otto is 12cm tall; Hazel is a grown newsreader. Shifting the synthesised
# audio up makes the voice small and chirpy to match the body. 1.0 is Hazel
# unchanged; ~1.5 is full chipmunk. Tune by ear via /say?wav=true&pitch=N.
PITCH = 1.3

# Keep requests from wandering into unintelligible or explosive territory.
PITCH_MIN, PITCH_MAX = 0.5, 2.0

SAMPLE_RATE = 16000
BITS = 16
CHANNELS = 1

# Synthesised PCM keyed by text and voice. "found it!" is said on every
# successful hunt, so the first call pays and the rest are a file read.
CACHE_DIR = Path(__file__).parent / "phrases"

# Long enough for a cold CLR start, short enough that a wedged synthesiser
# doesn't hold the board's request open until it times out at 30s.
TIMEOUT_S = 15

# Reads the phrase from a file rather than taking it as an argument. The text
# is a model-supplied object name, and interpolating that into a PowerShell
# command is asking for trouble - a stray quote breaks it and a backtick does
# something worse. A UTF-8 file has no quoting rules to get wrong.
_PS_SCRIPT = """
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$text = [System.IO.File]::ReadAllText($args[0], [System.Text.Encoding]::UTF8)
$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $wanted = $args[2]
    foreach ($v in $synth.GetInstalledVoices()) {
        if ($v.VoiceInfo.Name -eq $wanted) { $synth.SelectVoice($wanted); break }
    }
    $synth.Rate = [int]$args[3]
    $fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(
        %(rate)d,
        [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,
        [System.Speech.AudioFormat.AudioChannel]::Mono)
    $synth.SetOutputToWaveFile($args[1], $fmt)
    $synth.Speak($text)
} finally {
    $synth.Dispose()
}
""" % {"rate": SAMPLE_RATE}


def _cache_path(text: str, voice: str, rate: int, pitch: float) -> Path:
    key = hashlib.sha1(f"{voice}|{rate}|{pitch:.2f}|{text}".encode()).hexdigest()[:16]
    return CACHE_DIR / f"{key}.pcm"


def _pitch_shift(pcm: bytes, factor: float) -> bytes:
    """Raise the pitch by resampling: drop the sample count by `factor` and let
    the board's fixed 16kHz clock play the rest faster.

    This shifts speed along with pitch, which is what makes it sound like a
    small creature rather than an EQ knob. synthesise() slows SAPI down to give
    most of the tempo back, so the words stay easy to follow.
    """
    if abs(factor - 1.0) < 0.01:
        return pcm

    src = array.array("h")
    src.frombytes(pcm)
    if len(src) < 2:
        return pcm

    n_out = int((len(src) - 1) / factor)
    out = array.array("h", bytes(2 * n_out))
    for i in range(n_out):
        pos = i * factor
        j = int(pos)
        frac = pos - j
        out[i] = int(src[j] + (src[j + 1] - src[j]) * frac)
    return out.tobytes()


def _strip_wav_header(wav_path: Path) -> bytes:
    """Pull the PCM payload out, and refuse anything that isn't the agreed format.

    SAPI honours the format we ask for, so a mismatch here means something
    changed underneath us. Better to fail loudly than to send the board audio
    at the wrong rate, which sounds like a broken DAC rather than a bad file.
    """
    with wave.open(str(wav_path), "rb") as w:
        got = (w.getnchannels(), w.getsampwidth() * 8, w.getframerate())
        want = (CHANNELS, BITS, SAMPLE_RATE)
        if got != want:
            raise RuntimeError(f"SAPI returned {got}, expected {want}")
        return w.readframes(w.getnframes())


_edge_down_until = 0.0


def _edge_usable() -> bool:
    return edge_tts is not None and time.monotonic() >= _edge_down_until


async def _edge_stream(text: str, rate_pct: int) -> bytes:
    mp3 = bytearray()
    communicate = edge_tts.Communicate(text, EDGE_VOICE, rate=f"{rate_pct:+d}%")
    async for chunk in communicate.stream():
        if chunk["type"] == "audio":
            mp3 += chunk["data"]
    return bytes(mp3)


def _mp3_to_pcm(mp3: bytes) -> bytes:
    """Decode Edge's 24kHz mp3 down to the board's 16kHz mono PCM.

    PyAV rather than an ffmpeg.exe on PATH, because the wheel carries its own
    FFmpeg and the machine doesn't have one.
    """
    container = av.open(io.BytesIO(mp3))
    resampler = av.AudioResampler(format="s16", layout="mono", rate=SAMPLE_RATE)
    pcm = bytearray()
    for frame in container.decode(audio=0):
        for out in resampler.resample(frame):
            pcm += bytes(out.planes[0])[: out.samples * 2]
    for out in resampler.resample(None):
        pcm += bytes(out.planes[0])[: out.samples * 2]
    return bytes(pcm)


def _normalise(pcm: bytes, target: float = 0.9) -> bytes:
    """Bring the peak up to `target` of full scale.

    SAPI peaks near full scale and the firmware's chime level was picked
    relative to that; decoded mp3 sits lower. Level-matching here means the
    engines swapping under Otto doesn't change how loud he is.
    """
    samples = array.array("h")
    samples.frombytes(pcm)
    peak = max(abs(s) for s in samples) or 1
    gain = min(8.0, target * 32767 / peak)
    if gain <= 1.05:
        return pcm
    for i, s in enumerate(samples):
        samples[i] = max(-32768, min(32767, int(s * gain)))
    return samples.tobytes()


def _synth_edge(text: str, rate: int, pitch: float) -> bytes:
    """Neural PCM for `text`, or an exception the caller turns into fallback."""
    # Edge takes tempo as a plain percentage: convert the user's SAPI-scale
    # rate (roughly 3^(rate/10)x) and give back the speed the pitch resample
    # will take.
    mult = 3 ** (rate / 10) / pitch
    rate_pct = max(-75, min(100, round((mult - 1) * 100)))

    # asyncio.run in a worker thread, because synthesise() gets called from
    # inside uvicorn's event loop where a second run() is an error, and from
    # the CLI where there is no loop at all. wait_for bounds the thread's
    # life, so the executor's exit never hangs on a wedged socket.
    async def go() -> bytes:
        return await asyncio.wait_for(_edge_stream(text, rate_pct), EDGE_TIMEOUT_S)

    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
        mp3 = pool.submit(asyncio.run, go()).result()
    if not mp3:
        raise RuntimeError("edge-tts returned no audio")
    return _pitch_shift(_normalise(_mp3_to_pcm(mp3)), pitch)


def _cache_write(path: Path, pcm: bytes) -> None:
    # Via a temp name in the same directory, so a concurrent reader never sees
    # a half-written cache entry.
    CACHE_DIR.mkdir(exist_ok=True)
    staging = path.with_suffix(".partial")
    staging.write_bytes(pcm)
    staging.replace(path)


def synthesise(
    text: str, voice: str = PREFERRED_VOICE, rate: int = 0, pitch: float = PITCH
) -> bytes:
    """Raw 16kHz mono 16-bit PCM for `text`. Cached on disk by text, voice,
    rate and pitch.

    Tries the Edge neural voice first and falls back to SAPI. `rate` is SAPI's
    own scale, -10 to 10, where 0 is normal. `pitch` is a multiplier on the
    voice's pitch; see PITCH.
    """
    text = text.strip()
    if not text:
        raise ValueError("nothing to say")
    if not PITCH_MIN <= pitch <= PITCH_MAX:
        raise ValueError(f"pitch {pitch} outside {PITCH_MIN}-{PITCH_MAX}")

    # The Edge cache is keyed by the Edge voice, so a phrase that SAPI covered
    # during an outage still gets its neural version when the net comes back.
    edge_cached = _cache_path(text, EDGE_VOICE, rate, pitch)
    if edge_cached.exists():
        return edge_cached.read_bytes()

    if _edge_usable():
        try:
            pcm = _synth_edge(text, rate, pitch)
            _cache_write(edge_cached, pcm)
            return pcm
        except Exception as exc:
            global _edge_down_until
            _edge_down_until = time.monotonic() + EDGE_RETRY_S
            print(f"[SAY] edge-tts failed ({exc!r}); SAPI for the next {EDGE_RETRY_S}s")

    return _synth_sapi(text, voice, rate, pitch)


def _synth_sapi(text: str, voice: str, rate: int, pitch: float) -> bytes:
    cached = _cache_path(text, voice, rate, pitch)
    if cached.exists():
        return cached.read_bytes()

    # The resample speeds speech up by `pitch` as a side effect. SAPI's rate
    # scale is roughly 3^(rate/10)x, so this many steps slower cancels most of
    # it - "most" on purpose, since a slightly quick delivery reads as eager.
    sapi_rate = max(-10, min(10, rate - round(10 * math.log(pitch, 3))))

    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        txt_path = tmp_dir / "phrase.txt"
        wav_path = tmp_dir / "phrase.wav"
        ps_path = tmp_dir / "say.ps1"

        txt_path.write_text(text, encoding="utf-8")
        ps_path.write_text(_PS_SCRIPT, encoding="utf-8")

        result = subprocess.run(
            [
                "powershell.exe",
                "-NoProfile",
                "-NonInteractive",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(ps_path),
                str(txt_path),
                str(wav_path),
                voice,
                str(sapi_rate),
            ],
            capture_output=True,
            text=True,
            timeout=TIMEOUT_S,
        )
        if result.returncode != 0 or not wav_path.exists():
            raise RuntimeError(f"SAPI failed: {result.stderr.strip() or 'no output'}")

        pcm = _pitch_shift(_strip_wav_header(wav_path), pitch)

    _cache_write(cached, pcm)
    return pcm


def duration_ms(pcm: bytes) -> int:
    """How long `pcm` will take to play. Handy for logs and for timeouts."""
    return round(len(pcm) * 1000 / (SAMPLE_RATE * CHANNELS * BITS // 8))


def to_wav(pcm: bytes) -> bytes:
    """Wrap PCM back up as a WAV, for listening to it on the PC."""
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(CHANNELS)
        w.setsampwidth(BITS // 8)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm)
    return buf.getvalue()


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        raise SystemExit(2)

    phrase = sys.argv[1]
    pcm = synthesise(phrase)
    engine = "SAPI" if _edge_down_until else "edge"
    print(f"{len(pcm)} bytes, {duration_ms(pcm)}ms via {engine}")

    if len(sys.argv) > 2:
        Path(sys.argv[2]).write_bytes(to_wav(pcm))
        print(f"wrote {sys.argv[2]}")
