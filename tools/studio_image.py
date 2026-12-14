#!/usr/bin/env python3
"""Packs the web build of DoorMoji Studio into the image of the flash partition "studio" (format: main/web.h).

    tools/studio_image.py DIR OUT.bin

DIR holds index.html, doormoji_studio.js and doormoji_studio_bg.wasm (web.sh of DoorMoji Studio). Each file goes in
with gzip, because the browser unpacks it (Content-Encoding: gzip).
"""
import gzip
import os
import struct
import sys
import zlib

MAX, SIZE = 16, 0x2E0000

src, out = sys.argv[1], sys.argv[2]
names = sorted(n for n in os.listdir(src) if os.path.isfile(os.path.join(src, n)))
if not 0 < len(names) <= MAX or any(len(n.encode()) > 31 for n in names):
    sys.exit(f"{src}: 1 to {MAX} files with names of 31 bytes or less")
blobs = [gzip.compress(open(os.path.join(src, n), "rb").read(), 9, mtime=0) for n in names]
table, off = b"", 12 + 40 * MAX
for n, b in zip(names, blobs):
    table += struct.pack("<32sII", n.encode(), off, len(b))
    off += len(b)
if off > SIZE:
    sys.exit(f"{off} bytes: larger than the partition ({SIZE} bytes)")
data = table.ljust(40 * MAX, b"\0") + b"".join(blobs)
with open(out, "wb") as f:
    f.write(b"DMW1" + struct.pack("<II", len(names), zlib.crc32(data)) + data)
print(f"{out}: {len(names)} files, {off} bytes")
