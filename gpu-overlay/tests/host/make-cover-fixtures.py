"""Generate playable synthetic audio with real, independently encoded JPEG/PNG covers."""
import base64
import os
from pathlib import Path
import struct
import sys
import subprocess
import zlib

OUT = Path(sys.argv[1])
FFMPEG = os.environ.get("DSEE_FFMPEG", "ffmpeg")
OUT.mkdir(parents=True, exist_ok=True)


def encode(source, name, *args):
    path = OUT / name
    subprocess.run([FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-i", source,
                    *args, "-threads", "1", str(path)], check=True)
    return path.read_bytes()


def syncsafe(n):
    return bytes((n >> shift) & 127 for shift in (21, 14, 7, 0))


def stuff(data):
    return b"".join(bytes([b]) + (b"\0" if b == 255 and
                   (i + 1 == len(data) or data[i + 1] == 0 or data[i + 1] >= 224) else b"")
                   for i, b in enumerate(data))


def frame(version, name, data, flags=0):
    n = len(data)
    if version == 2:
        return name + n.to_bytes(3, "big") + data
    return name + (syncsafe(n) if version == 4 else n.to_bytes(4, "big")) + bytes([0, flags]) + data


def apic(image, mime=b"", kind=3, encoding=0, desc=b""):
    return bytes([encoding]) + mime + b"\0" + bytes([kind]) + desc + (b"\0\0" if encoding in (1, 2) else b"\0") + image


def mp3(name, version, frames, flags=0):
    body = b"".join(frames)
    if version < 4 and flags & 128:
        body = stuff(body)
    header = b"ID3" + bytes([version, 0, flags]) + syncsafe(len(body))
    (OUT / name).write_bytes(header + body + (b"3DI" + header[3:] if flags & 16 else b"") + audio)


def block(kind, data):
    return bytes([kind]) + len(data).to_bytes(3, "big") + data


def picture(image, kind=3, mime=b"image/png", description=b""):
    return (struct.pack(">II", kind, len(mime)) + mime + struct.pack(">I", len(description))
            + description + struct.pack(">IIIII", 160, 128, 24, 0, len(image)) + image)

def adam7_png():
    width, height = 320, 320
    rows = bytearray()
    for x0, y0, dx, dy in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
                            (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)):
        for y in range(y0, height, dy):
            rows.append(0)
            for x in range(x0, width, dx):
                rows.extend((255, 255, 0) if x < width // 2 else (0, 0, 255))
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 1))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


red = encode("color=c=red:s=160x128", "red.jpg", "-frames:v", "1", "-pix_fmt", "yuvj420p")
green = encode("color=c=lime:s=160x128", "green.png", "-frames:v", "1")
blue = encode("color=c=blue:s=160x128", "blue.jpg", "-frames:v", "1", "-pix_fmt", "yuvj420p")
yellow = encode("color=c=yellow:s=160x128", "yellow.png", "-frames:v", "1")
encode("color=c=magenta:s=160x128", "cover.jpg", "-frames:v", "1", "-pix_fmt", "yuvj420p")
audio = encode("sine=frequency=440:duration=0.15", "plain.mp3", "-id3v2_version", "0", "-write_xing", "0")
flac = encode("sine=frequency=523:duration=0.15", "plain.flac")
assert flac[:8] == b"fLaC\0\0\0\x22"
audio_start = 4
while True:
    last = flac[audio_start] & 128
    audio_start += 4 + int.from_bytes(flac[audio_start + 1:audio_start + 4], "big")
    if last:
        break

mp3("v23-jpeg.mp3", 3, [frame(3, b"APIC", apic(red, b"image/jpeg", encoding=1,
                                              desc=b"\xff\xfe" + "Обложка".encode("utf-16-le")))])
mp3("v23-png.mp3", 3, [frame(3, b"APIC", apic(green, b"image/png", desc=b"Caf\xe9"))])
mp3("v23-long.mp3", 3, [frame(3, b"APIC", apic(green, b"image/png", desc=b"long " * 1200))])
mp3("v23-empty-mime.mp3", 3, [frame(3, b"APIC", apic(red))])
mp3("v23-adam7.mp3", 3, [frame(3, b"APIC", apic(adam7_png(), b"image/png"))])
mp3("v23-unsync.mp3", 3, [frame(3, b"APIC", apic(red, b"image/jpeg", 0)),
                          frame(3, b"APIC", apic(blue, b"image/jpeg")),
                          frame(3, b"TIT2", b"\x00Unsynchronised title")], 128)
mp3("v22-pic.mp3", 2, [frame(2, b"PIC", b"\0PNG\x03Pic\0" + green)])
mp3("v24-syncsafe.mp3", 4, [frame(4, b"PRIV", b"test\0" + bytes(400)),
                            frame(4, b"APIC", apic(yellow, b"image/png", encoding=3,
                                                  desc="表紙".encode()))], 16)
body = apic(blue, b"image/jpeg", encoding=2, desc="表紙".encode("utf-16-be"))
for name, tag, flag in [("v24-frame.mp3", 0, 0x02), ("v24-tag.mp3", 128, 0)]:
    mp3(name, 4, [frame(4, b"APIC", b"\x07" + syncsafe(len(body)) + stuff(body), flag | 0x41)], tag)
broken = green[:len(green) // 2]
mp3("damaged.mp3", 3, [frame(3, b"APIC", apic(broken, b"image/png"))])
mp3("damaged-jpeg.mp3", 3, [frame(3, b"APIC", apic(red[:red.index(b"\xff\xda") + 20] + b"\xff\xd9"))])
mp3("multiple.mp3", 3, [frame(3, b"APIC", apic(broken)),
                        frame(3, b"APIC", apic(green, kind=4)),
                        frame(3, b"APIC", apic(red, kind=4))])
mp3("two-fronts.mp3", 3, [frame(3, b"APIC", apic(broken)),
                          frame(3, b"APIC", apic(blue))])
mp3("prefer-front.mp3", 3, [frame(3, b"APIC", apic(red, kind=4)),
                            frame(3, b"APIC", apic(yellow))])
comment = b"DESCRIPTION=" + b"x" * 400_000
vorbis = struct.pack("<III", 0, 1, len(comment)) + comment
prefix = flac[:42] + block(1, bytes(900_000)) + block(4, vorbis) + block(1, b"") * 256
(OUT / "blocks.flac").write_bytes(prefix + block(6, picture(red, 4, b"image/jpeg"))
                                 + block(6, picture(blue + bytes(8 * 1024 * 1024), mime=b"image/jpeg"))
                                 + block(0x86, picture(yellow, mime=b"")) + flac[audio_start:])
(OUT / "within-limit.flac").write_bytes(flac[:42] + block(0x86, picture(blue + bytes(3 * 1024 * 1024), mime=b"image/jpeg") ) + flac[audio_start:])
(OUT / "fallback.flac").write_bytes(prefix + block(6, picture(green, 4))
                                   + block(0x86, picture(broken)) + flac[audio_start:])
encoded = b"METADATA_BLOCK_PICTURE=" + base64.b64encode(picture(green))
(OUT / "base64.flac").write_bytes(flac[:42] + block(0x84, struct.pack("<III", 0, 1, len(encoded))
                                                    + encoded) + flac[audio_start:])
