"""Generate a synthetic large baseline JPEG for bounded-read tests."""
import os
from pathlib import Path
import subprocess
import sys

size = 2041
row = bytes((240, 0, 0)) * (size // 2) + bytes((0, 0, 240)) * (size - size // 2)
image = f"P6\n{size} {size}\n255\n".encode() + row * size
subprocess.run([os.environ.get("CJPEG", "cjpeg"), "-baseline", "-outfile", str(Path(sys.argv[1]))],
               input=image, check=True)
