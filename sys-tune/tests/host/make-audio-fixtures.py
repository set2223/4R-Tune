"""Create local decoder fixtures from a deterministic synthetic tone."""
from pathlib import Path
import math
import os
import shutil
import struct
import subprocess
import wave

import sys

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
ffmpeg = os.environ.get("DSEE_FFMPEG") or shutil.which("ffmpeg") or shutil.which("ffmpeg.exe")
if not ffmpeg:
    sys.exit("Install ffmpeg or set DSEE_FFMPEG to its executable.")


def write_wave(name, rate, frames):
    with wave.open(str(out / name), "wb") as file:
        file.setparams((2, 2, rate, frames, "NONE", "PCM"))
        pcm = bytearray()
        for i in range(frames):
            pcm.extend(struct.pack("<hh", int(6000 * math.sin(i * 2 * math.pi * 1000 / rate)),
                                   int(4000 * math.sin(i * 2 * math.pi * 500 / rate))))
        file.writeframes(pcm)


write_wave("short.wav", 48000, 31)
write_wave("short44.wav", 44100, 31)
write_wave("tone.wav", 44100, 12000)
for file, args in (
    ("16.flac", ["-c:a", "flac", "-sample_fmt", "s16"]),
    ("tone.mp3", ["-c:a", "libmp3lame", "-b:a", "128k"]),
    ("hires.flac", ["-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24", "-ar", "96000"]),
    ("24.wav", ["-c:a", "pcm_s24le", "-ar", "48000"]),
    ("float.wav", ["-c:a", "pcm_f32le", "-ar", "48000"]),
):
    subprocess.run([ffmpeg, "-v", "error", "-nostdin", "-y", "-i", out / "tone.wav",
                    *args, out / file], check=True)
