"""Generate progressive JPEG regression inputs using libjpeg-turbo cjpeg."""
from pathlib import Path
import struct
import subprocess
import tempfile

import os
import sys

out = Path(sys.argv[1])
cjpeg = os.environ.get("CJPEG", "cjpeg")
out.mkdir(parents=True, exist_ok=True)

with tempfile.TemporaryDirectory(dir=out) as temporary:
    temp = Path(temporary)
    audio_path = temp / "audio.flac"
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i",
                    "sine=frequency=523:sample_rate=96000:duration=0.075", "-ac", "2",
                    "-sample_fmt", "s32", "-c:a", "flac", str(audio_path)], check=True)
    audio = audio_path.read_bytes()
    assert audio[:8] == b"fLaC\x00\x00\x00\x22"
    stream = int.from_bytes(audio[18:26], "big")
    assert stream >> 44 == 96000 and ((stream >> 36) & 31) + 1 == 24
    for name, size, color, scans in [
        ("interleaved-red", 1448, (240, 20, 15), "0 1 2: 0 0 0 0; 0: 1 63 0 0; 1: 1 63 0 0; 2: 1 63 0 0;"),
        ("separate-green", 1600, (20, 220, 40), "0: 0 0 0 0; 0: 1 63 0 0; 1: 0 0 0 0; 1: 1 63 0 0; 2: 0 0 0 0; 2: 1 63 0 0;"),
        ("point-blue", 1448, (30, 50, 220), "0 1 2: 0 0 0 1; 0: 1 63 0 0; 1: 1 63 0 0; 2: 1 63 0 0; 0 1 2: 0 0 1 0;"),
        ("interleaved-yellow", 1448, (230, 210, 20), "0 1 2: 0 0 0 0; 0: 1 63 0 0; 1: 1 63 0 0; 2: 1 63 0 0;"),
        ("split", 1448, (0, 0, 0), "0 1 2: 0 0 0 0; 0: 1 63 0 0; 1: 1 63 0 0; 2: 1 63 0 0;"),
        ("split-y", 1448, (0, 0, 0), "0 1 2: 0 0 0 0; 0: 1 63 0 0; 1: 1 63 0 0; 2: 1 63 0 0;"),
    ]:
        ppm = temp / "input.ppm"
        row = bytes(color) * size
        if name == "split":
            row = bytes((240, 20, 15)) * (size // 2) + bytes((30, 50, 220)) * (size // 2)
        if name == "split-y":
            image_data = bytes((240, 20, 15)) * size * (size // 2) + bytes((30, 50, 220)) * size * (size // 2)
        else:
            image_data = row * size
        ppm.write_bytes(f"P6\n{size} {size}\n255\n".encode() + image_data)
        script = temp / "scan.txt"
        script.write_text(scans)
        image = out / (name + ".jpg")
        quality = "25" if name == "point-blue" else "90"
        subprocess.run([str(cjpeg), "-quality", quality, "-restart", "16B", "-scans", str(script), "-outfile", str(image), str(ppm)], check=True)
        jpeg = image.read_bytes()
        mime = b"image/jpeg"
        picture = struct.pack(">II", 3, len(mime)) + mime + struct.pack(">IIIIII", 0, 0, 0, 24, 0, len(jpeg)) + jpeg
        flac = audio[:42] + b"\x06" + len(picture).to_bytes(3, "big") + picture + audio[42:]
        (out / (name + ".flac")).write_bytes(flac)
