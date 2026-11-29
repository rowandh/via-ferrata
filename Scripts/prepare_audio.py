"""Prepare the pinned ambience loops with Python and macOS Core Audio."""

from array import array
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import urllib.request
import wave

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "research/audio.json"
RATE = 48000


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def db(value):
    return 20 * math.log10(max(value, 1e-12))


def verified_source(item, staging, restore_sources):
    details = item["source"]
    source = ROOT / details["path"]
    if not source.is_file() and restore_sources:
        with urllib.request.urlopen(details["downloadUrl"], timeout=90) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != details["sha256"]:
            raise RuntimeError(f"Remote source hash changed: {source.name}")
        restored = staging / source.name
        restored.write_bytes(data)
        source.parent.mkdir(parents=True, exist_ok=True)
        restored.replace(source)
    if not source.is_file() or sha(source) != details["sha256"]:
        raise RuntimeError(f"Missing or changed source: {source}. Restore the pinned original.")
    return source


def prepare_loop(item, source, output):
    channels = item["channels"]
    converted = output.with_suffix(".resampled.wav")
    subprocess.run(
        ["/usr/bin/afconvert", "-f", "WAVE", "-d", f"LEI16@{RATE}", "-r", "127",
         str(source), str(converted)],
        check=True,
    )
    with wave.open(str(converted), "rb") as reader:
        source_channels = reader.getnchannels()
        if reader.getframerate() != RATE or reader.getsampwidth() != 2:
            raise RuntimeError(f"Unexpected resampling format for {source}")
        samples = array("h", reader.readframes(reader.getnframes()))
    if sys.byteorder != "little":
        samples.byteswap()
    if channels == 1 and source_channels == 2:
        values = array("f", ((samples[i] + samples[i + 1]) / 65536
                              for i in range(0, len(samples), 2)))
    elif channels == source_channels:
        values = array("f", (sample / 32768 for sample in samples))
    else:
        raise RuntimeError(f"Unsupported channel conversion for {source}")

    settings = item["preparation"]
    start = round(settings["startSeconds"] * RATE) * channels
    fade = round(settings["crossfadeSeconds"] * RATE)
    count = round(settings["durationSeconds"] * RATE) + fade
    values = values[start:start + count * channels]
    if start < 0 or fade < 2 or len(values) != count * channels or count <= 2 * fade:
        raise RuntimeError(f"Source cannot supply the requested loop: {item['name']}")
    dc = [math.fsum(values[channel::channels]) / count for channel in range(channels)]
    for i in range(len(values)):
        values[i] -= dc[i % channels]
    loop = values[fade * channels:-fade * channels]
    for frame in range(fade):
        theta = frame / (fade - 1) * math.pi / 2
        tail_weight, head_weight = math.cos(theta), math.sin(theta)
        for channel in range(channels):
            tail = values[(count - fade + frame) * channels + channel]
            head = values[frame * channels + channel]
            loop.append(tail * tail_weight + head * head_weight)

    rms = math.sqrt(math.fsum(sample * sample for sample in loop) / len(loop))
    peak = max(abs(sample) for sample in loop)
    if rms < 1e-5:
        raise RuntimeError(f"Unexpected silence in {item['name']}")
    gain = min(10 ** (settings["targetRmsDbfs"] / 20) / rms, 10 ** (-6 / 20) / peak)
    rng = random.Random(271828)
    pcm = array("h", (round(max(-32768, min(32767, sample * gain * 32768
                                           + rng.random() - rng.random())))
                      for sample in loop))
    raw = array("h", pcm)
    if sys.byteorder != "little":
        raw.byteswap()
    with wave.open(str(output), "wb") as writer:
        writer.setnchannels(channels)
        writer.setsampwidth(2)
        writer.setframerate(RATE)
        writer.writeframes(raw.tobytes())

    jump = max(abs(pcm[channel] - pcm[-channels + channel])
               for channel in range(channels)) / 32768
    step_rms = math.sqrt(
        math.fsum((pcm[i] - pcm[i - channels]) ** 2 for i in range(channels, len(pcm)))
        / (len(pcm) - channels)
    ) / 32768
    result = {
        "name": item["name"],
        "path": item["path"],
        "sha256": sha(output),
        "bytes": output.stat().st_size,
        "sampleRate": RATE,
        "bitDepth": 16,
        "channels": channels,
        "durationSeconds": len(pcm) / channels / RATE,
        "rmsDbfs": db(rms * gain),
        "peakDbfs": db(peak * gain),
        "gainDb": db(gain),
        "seamJumpDbfs": db(jump),
        "seamJumpOverAdjacentDifferenceRms": jump / max(step_rms, 1e-12),
        "clippedSamples": sum(abs(sample) >= 32767 for sample in pcm),
    }
    if result["clippedSamples"] or jump > max(0.02, step_rms * 6):
        raise RuntimeError(f"Loop clipping or seam check failed: {result}")
    if item["derivedSha256"] != result["sha256"]:
        raise RuntimeError(f"Derived bytes changed for {item['name']}. Check the Core Audio version.")
    return result


def prepare(restore_sources=False):
    status = ROOT / "Saved/audio-prepare-result.json"
    status.unlink(missing_ok=True)
    manifest = json.loads(MANIFEST.read_text())
    audio_dir = ROOT / "Assets/Audio"
    audio_dir.mkdir(parents=True, exist_ok=True)
    results = []
    with tempfile.TemporaryDirectory(prefix=".prepare-", dir=audio_dir) as temporary:
        staging = Path(temporary)
        for item in manifest["sounds"]:
            source = verified_source(item, staging, restore_sources)
            filename = Path(item["path"]).name
            results.append(prepare_loop(item, source, staging / filename))
        for result in results:
            output = ROOT / result["path"]
            (staging / output.name).replace(output)
            print(json.dumps(result), flush=True)

    status.parent.mkdir(parents=True, exist_ok=True)
    status.write_text(json.dumps({"prepared": True, "sounds": results}, indent=2) + "\n")
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--restore-sources", action="store_true",
                        help="Recover missing originals from the pinned source URLs")
    prepare(parser.parse_args().restore_sources)
