#!/usr/bin/env python3
"""Convert a raw image to Android sparse format with ONLY RAW (0xCAC1) and FILL (0xCAC2) chunks.

No DONT_CARE (0xCAC3) chunks are ever emitted, per UniXNU-muyu INSTALL.md section 7.1.
"""
import struct
import sys
from pathlib import Path

MAGIC = 0xED26FF3A
RAW = 0xCAC1
FILL = 0xCAC2
BLK = 4096
MAX_BLOCKS_PER_CHUNK = 1024  # 4 MiB per sparse chunk


def convert(src: Path, dst: Path):
    size = src.stat().st_size
    if size % BLK != 0:
        raise SystemExit(f"raw size {size} is not a multiple of {BLK}")
    total_blocks = size // BLK

    # First pass: classify runs of zero vs non-zero blocks (in max-chunk sized units)
    runs = []
    cur_type = None
    cur_count = 0
    with src.open("rb") as f:
        remaining = total_blocks
        while remaining > 0:
            n = min(remaining, MAX_BLOCKS_PER_CHUNK)
            data = f.read(n * BLK)
            if not data or len(data) % BLK:
                raise SystemExit("short read")
            kind = "Z" if data == b"\x00" * len(data) else "R"
            # split non-zero runs on all-zero inner subruns? Keep simple: RAW chunks are fine.
            if kind != cur_type:
                if cur_type is not None:
                    runs.append((cur_type, cur_count))
                cur_type = kind
                cur_count = 0
            cur_count += n
            remaining -= n
    if cur_type is not None:
        runs.append((cur_type, cur_count))

    chunks = []
    blk = 0
    with src.open("rb") as f:
        for kind, bcount in runs:
            pos = 0
            while pos < bcount:
                step = min(bcount - pos, MAX_BLOCKS_PER_CHUNK)
                f.seek(blk * BLK)
                data = f.read(step * BLK)
                if kind == "Z":
                    fill_val = struct.unpack("<I", data[:4])[0]
                    chunks.append(struct.pack("<HHII", FILL, 1, step, 16) + struct.pack("<I", fill_val))
                else:
                    chunks.append(struct.pack("<HHII", RAW, 1, step, 12 + len(data)) + data)
                pos += step
                blk += step

    header = struct.pack("<IHHHHIIII", MAGIC, 1, 0, 28, 12, BLK, total_blocks, len(chunks), 0)
    tmp = dst.with_suffix(dst.suffix + ".part")
    with tmp.open("wb") as out:
        out.write(header)
        for c in chunks:
            out.write(c)
    tmp.replace(dst)
    print(f"sparse written: {dst} ({dst.stat().st_size} bytes, {len(chunks)} chunks, {total_blocks} blocks)")


if __name__ == "__main__":
    convert(Path(sys.argv[1]), Path(sys.argv[2]))
