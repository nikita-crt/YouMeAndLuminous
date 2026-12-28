#!/usr/bin/env python3
"""Minimal Nitroplus NPK2/NPK3 archive reader (AES-256-CBC + zstd/deflate).

Supports segmented archives and on-demand single-entry reads so installers
never need to dump gigabytes of temporary files onto disk.
"""

from __future__ import annotations

import os
import struct
import subprocess
import zlib
from dataclasses import dataclass
from typing import BinaryIO

from cryptography.hazmat.primitives import padding
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

try:
    from compression import zstd as _stdlib_zstd  # Python 3.14+
except Exception:
    _stdlib_zstd = None

try:
    import zstandard as _zstd  # type: ignore[import-not-found]
except Exception:
    _zstd = None


@dataclass(frozen=True)
class NpkSegment:
    offset: int
    aligned_size: int
    real_size: int
    decompressed_size: int

    @property
    def is_compressed(self) -> bool:
        return self.real_size < self.decompressed_size


@dataclass(frozen=True)
class NpkEntry:
    path: str
    file_size: int
    segments: tuple[NpkSegment, ...]


class NpkArchive:
    """Reader for a single Nitroplus NPK2/NPK3 package."""

    def __init__(self, filepath: str | os.PathLike[str], key: bytes, encoding: str = "utf-8") -> None:
        self.filepath = str(filepath)
        if len(key) != 32:
            raise ValueError(f"Expected 32-byte AES-256 key, got {len(key)} bytes")
        self.key = key
        self.encoding = encoding
        self._fp: BinaryIO = open(self.filepath, "rb")
        self._zstd_dctx = _zstd.ZstdDecompressor() if _zstd is not None else None

        magic = self._fp.read(4)
        if magic == b"NPK3":
            self.version = 3
        elif magic == b"NPK2":
            self.version = 2
        else:
            self._fp.close()
            raise ValueError(f"Unsupported NPK magic {magic!r} in {self.filepath}")

        self.minor_version = struct.unpack("<I", self._fp.read(4))[0]
        self.iv = self._fp.read(16)
        self.entry_count, table_size = struct.unpack("<II", self._fp.read(8))
        enc_table = self._fp.read(table_size)
        raw_table = self._decrypt(enc_table)

        self.entries: list[NpkEntry] = []
        self.by_path: dict[str, NpkEntry] = {}
        pos = 0
        limit = len(raw_table)
        while pos + 1 < limit:
            pos += 1  # segmentation mode
            path_len = struct.unpack_from("<H", raw_table, pos)[0]
            pos += 2
            rel_path = raw_table[pos : pos + path_len].decode(self.encoding, errors="replace").replace("\\", "/")
            pos += path_len
            file_size = struct.unpack_from("<I", raw_table, pos)[0]
            pos += 4
            pos += 32  # SHA-256
            seg_count = struct.unpack_from("<I", raw_table, pos)[0]
            pos += 4
            segs = []
            for _ in range(seg_count):
                off, aln, real, decomp = struct.unpack_from("<QIII", raw_table, pos)
                pos += 20
                segs.append(NpkSegment(off, aln, real, decomp))
            entry = NpkEntry(rel_path, file_size, tuple(segs))
            self.entries.append(entry)
            self.by_path[rel_path.lower()] = entry

    def close(self) -> None:
        if not self._fp.closed:
            self._fp.close()

    def __enter__(self) -> "NpkArchive":
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def _decrypt(self, data: bytes) -> bytes:
        decryptor = Cipher(algorithms.AES(self.key), modes.CBC(self.iv)).decryptor()
        padded = decryptor.update(data) + decryptor.finalize()
        unpadder = padding.PKCS7(128).unpadder()
        return unpadder.update(padded) + unpadder.finalize()

    def _decompress(self, data: bytes, expected_size: int = 0) -> bytes:
        if self.version == 3:
            if _stdlib_zstd is not None:
                return _stdlib_zstd.decompress(data)
            if self._zstd_dctx is not None:
                return self._zstd_dctx.decompress(data, max_output_size=max(expected_size, 1024 * 1024))
            res = subprocess.run(["zstd", "-d", "-q", "-c"], input=data, capture_output=True, check=True)
            return res.stdout
        return zlib.decompress(data, -zlib.MAX_WBITS)

    def read(self, entry: str | NpkEntry) -> bytes:
        if isinstance(entry, str):
            found = self.by_path.get(entry.replace("\\", "/").lower())
            if found is None:
                raise KeyError(f"Entry not found in {self.filepath}: {entry}")
            entry = found

        out = bytearray()
        for seg in entry.segments:
            self._fp.seek(seg.offset)
            enc = self._fp.read(seg.aligned_size)
            chunk = self._decrypt(enc)
            if seg.is_compressed:
                chunk = self._decompress(chunk, seg.decompressed_size)
            out.extend(chunk)
        return bytes(out)

    def has(self, path: str) -> bool:
        return path.replace("\\", "/").lower() in self.by_path


def detect_totono_key(script_npk_path: str | os.PathLike[str]) -> tuple[str, bytes]:
    """Return the matching (edition_name, aes_key) for a Totono script.npk."""
    candidates = [
        (
            "JAST USA",
            bytes(
                [
                    0xE7, 0xE8, 0xA5, 0xF9, 0x9B, 0xAF, 0x7C, 0x73,
                    0xAE, 0x6B, 0xDF, 0x3D, 0x8C, 0x90, 0x26, 0x2F,
                    0xF2, 0x50, 0x25, 0xA1, 0x2D, 0xB5, 0x39, 0xF9,
                    0xCF, 0xD6, 0xE8, 0xE5, 0x79, 0x75, 0xB7, 0x98,
                ]
            ),
        ),
        (
            "Steam",
            bytes(
                [
                    0xF8, 0x37, 0x0F, 0x24, 0xCA, 0x4E, 0x84, 0x4C,
                    0x6E, 0xEB, 0xF8, 0xB8, 0x60, 0x19, 0x5B, 0x6D,
                    0x72, 0x26, 0xB0, 0x7D, 0x20, 0x1F, 0x40, 0x31,
                    0x9C, 0xBC, 0x11, 0x1D, 0x96, 0xE1, 0xC1, 0x31,
                ]
            ),
        ),
    ]
    last_err: Exception | None = None
    for edition, key in candidates:
        try:
            with NpkArchive(script_npk_path, key) as arc:
                if arc.entries:
                    return edition, key
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"Could not decrypt {script_npk_path} with known Totono NPK3 keys: {last_err}")


def detect_muramasa_key(script_npk_path: str | os.PathLike[str]) -> tuple[str, bytes]:
    """Return the matching (edition_name, aes_key) for a Muramasa script.npk."""
    candidates = [
        (
            "JAST USA",
            bytes(
                [
                    0x51, 0x83, 0x1A, 0x9E, 0x69, 0xEF, 0xA8, 0x5E,
                    0xE6, 0xC5, 0x51, 0xC2, 0x08, 0xDB, 0x18, 0x04,
                    0xB4, 0x37, 0x50, 0x23, 0x56, 0xAE, 0x1F, 0x5E,
                    0x29, 0xB1, 0x28, 0x88, 0x40, 0x3E, 0x78, 0xA8,
                ]
            ),
        ),
    ]
    last_err: Exception | None = None
    for edition, key in candidates:
        try:
            with NpkArchive(script_npk_path, key) as arc:
                if arc.entries:
                    return edition, key
        except Exception as exc:
            last_err = exc
    raise RuntimeError(f"Could not decrypt {script_npk_path} with known Muramasa NPK3 keys: {last_err}")
