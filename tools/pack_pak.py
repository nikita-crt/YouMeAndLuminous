#!/usr/bin/env python3
"""Pack loose assets or voice.xp3 directly into a single LRPK v1 archive.

Why: FAT32 on a real PSP Memory Stick handles ONE 944 MB voice.pak dramatically
better than 17,555 loose .ogg files:
  - USB copy drops from ~1 hour to a few minutes
  - Saves ~200-400 MB of 32 KB FAT32 cluster slack
  - Instant O(log N) voice lookup inside the PSP with ~380 KB RAM overhead

CLI usage:
    python3 tools/pack_pak.py --xp3 /path/to/voice.xp3 --out data/voice.pak
    python3 tools/pack_pak.py --dir data/voice --out data/voice.pak
"""

from __future__ import annotations

import argparse
import struct
import sys
import time
from pathlib import Path
from typing import Callable, List, Optional, Tuple

HEADER_FMT = "<4sIIIQ"
HEADER_SIZE = struct.calcsize(HEADER_FMT)  # 24 bytes
MAGIC = b"LRPK"
VERSION = 1


def _write_index_and_header(
    out_fp,
    index: List[Tuple[str, int, int]],
) -> None:
    index.sort(key=lambda item: item[0])
    index_offset = out_fp.tell()
    for name, offset, size in index:
        raw_name = name.encode("utf-8")
        out_fp.write(struct.pack("<H", len(raw_name)))
        out_fp.write(raw_name)
        out_fp.write(struct.pack("<QI", offset, size))
    out_fp.seek(0)
    out_fp.write(struct.pack(HEADER_FMT, MAGIC, VERSION, len(index), 0, index_offset))


def pack_voice_xp3_to_pak(
    xp3_path: Path,
    pak_path: Path,
    progress: Optional[Callable[[int, int], None]] = None,
    check_cancel: Optional[Callable[[], None]] = None,
) -> tuple[int, int]:
    """Stream all .ogg entries from voice.xp3 straight into a single voice.pak."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import xp3_extract

    entries = [e for e in xp3_extract.open_xp3(xp3_path) if Path(e.name).suffix.lower() == ".ogg"]
    entries.sort(key=lambda e: Path(e.name).stem.lower())
    total = len(entries)
    pak_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = pak_path.with_suffix(pak_path.suffix + ".tmp")

    index: List[Tuple[str, int, int]] = []
    seen: set[str] = set()
    total_bytes = 0

    try:
        with xp3_path.open("rb", buffering=4 * 1024 * 1024) as src_fp, tmp_path.open(
            "wb", buffering=4 * 1024 * 1024
        ) as dst_fp:
            dst_fp.write(b"\x00" * HEADER_SIZE)
            for i, entry in enumerate(entries, 1):
                if check_cancel is not None and i % 400 == 0:
                    check_cancel()
                stem = Path(entry.name).stem.lower()
                if not stem or stem in seen or len(stem.encode("utf-8")) > 255:
                    continue
                data = xp3_extract.read_entry(src_fp, entry)
                if not data:
                    continue
                seen.add(stem)
                off = dst_fp.tell()
                dst_fp.write(data)
                index.append((stem, off, len(data)))
                total_bytes += len(data)
                if progress is not None and (i % 400 == 0 or i == total):
                    progress(i, total)
            _write_index_and_header(dst_fp, index)
        tmp_path.replace(pak_path)
    finally:
        tmp_path.unlink(missing_ok=True)

    return len(index), total_bytes


def pack_dir_to_pak(
    src_dir: Path,
    pak_path: Path,
    exts: Tuple[str, ...] = (".ogg",),
    progress: Optional[Callable[[int, int], None]] = None,
) -> tuple[int, int]:
    """Pack loose files from an existing folder (e.g. data/voice/) into a .pak."""
    files = sorted(
        (p for p in src_dir.iterdir() if p.is_file() and p.suffix.lower() in exts),
        key=lambda p: p.stem.lower(),
    )
    total = len(files)
    pak_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = pak_path.with_suffix(pak_path.suffix + ".tmp")

    index: List[Tuple[str, int, int]] = []
    seen: set[str] = set()
    total_bytes = 0
    buf = 1024 * 1024

    try:
        with tmp_path.open("wb", buffering=4 * 1024 * 1024) as dst_fp:
            dst_fp.write(b"\x00" * HEADER_SIZE)
            for i, p in enumerate(files, 1):
                stem = p.stem.lower()
                if not stem or stem in seen or len(stem.encode("utf-8")) > 255:
                    continue
                sz = p.stat().st_size
                if sz == 0:
                    continue
                seen.add(stem)
                off = dst_fp.tell()
                with p.open("rb", buffering=buf) as fin:
                    while True:
                        chunk = fin.read(buf)
                        if not chunk:
                            break
                        dst_fp.write(chunk)
                index.append((stem, off, sz))
                total_bytes += sz
                if progress is not None and (i % 400 == 0 or i == total):
                    progress(i, total)
            _write_index_and_header(dst_fp, index)
        tmp_path.replace(pak_path)
    finally:
        tmp_path.unlink(missing_ok=True)

    return len(index), total_bytes


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack Yosuga no Sora voice files into a single LRPK voice.pak.")
    grp = parser.add_mutually_exclusive_group(required=True)
    grp.add_argument("--xp3", type=Path, help="Source voice.xp3 archive")
    grp.add_argument("--dir", type=Path, help="Source loose voice/ directory")
    parser.add_argument("--out", type=Path, required=True, help="Output .pak path (e.g. data/voice.pak)")
    args = parser.parse_args()

    t0 = time.monotonic()
    if args.xp3 is not None:
        count, nbytes = pack_voice_xp3_to_pak(
            args.xp3,
            args.out,
            progress=lambda i, n: print(f"  packing: {i:,} / {n:,}", flush=True),
        )
    else:
        count, nbytes = pack_dir_to_pak(
            args.dir,
            args.out,
            progress=lambda i, n: print(f"  packing: {i:,} / {n:,}", flush=True),
        )
    dt = time.monotonic() - t0
    print(f"Packed {count:,} entries ({nbytes / (1024 * 1024):.1f} MB) -> {args.out} in {dt:.1f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
