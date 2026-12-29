#!/usr/bin/env python3
"""Build a complete PSP/PC-ready data/ pack for You and Me and Her (Totono).

Pure Python Nitroplus NPK3 (AES-256-CBC + zstd) + Squirrel RIQS converter —
zero Mono, zero ffmpeg, zero copyrighted game assets bundled!
"""

from __future__ import annotations

import argparse
import io
import os
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Callable, List, Optional, Tuple

from PIL import Image

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))
if hasattr(sys, "_MEIPASS") and sys._MEIPASS not in sys.path:
    sys.path.insert(0, sys._MEIPASS)

import npk3_extract
import pack_pak
import sq_compile

PSP_W, PSP_H = 480, 272


def resize_bg(raw: bytes, dst: Path) -> bool:
    try:
        with Image.open(io.BytesIO(raw)) as im:
            rgb = im.convert("RGB")
            if rgb.size != (PSP_W, PSP_H):
                rgb = rgb.resize((PSP_W, PSP_H), Image.Resampling.LANCZOS)
            rgb.save(dst, format="PNG", optimize=False)
        return True
    except Exception:
        return False


def build_fx_crt(raw: bytes, dst: Path) -> bool:
    """Convert PC OVERLAY (neutral-128) CRT filter texture into a 480x272 RGBA blend overlay."""
    try:
        with Image.open(io.BytesIO(raw)) as im:
            rgb = im.convert("RGB")
            if rgb.size != (PSP_W, PSP_H):
                rgb = rgb.resize((PSP_W, PSP_H), Image.Resampling.BILINEAR)
            src = rgb.tobytes()
            out = bytearray(PSP_W * PSP_H * 4)
            j = 0
            for i in range(0, len(src), 3):
                r, g, b = src[i], src[i + 1], src[i + 2]
                lum = (r * 77 + g * 150 + b * 29) >> 8
                if lum < 128:
                    # Dark scanlines / aperture shadow / CRT corner vignette
                    a = min(210, int((128 - lum) * 1.35))
                    out[j] = 4
                    out[j + 1] = 12
                    out[j + 2] = 18
                    out[j + 3] = a
                else:
                    # Bright RGB phosphor grille glow
                    a = min(96, int((lum - 128) * 0.65))
                    out[j] = r
                    out[j + 1] = g
                    out[j + 2] = b
                    out[j + 3] = a
                j += 4
            rgba = Image.frombytes("RGBA", (PSP_W, PSP_H), bytes(out))
            rgba.save(dst, format="PNG", optimize=False)
        return True
    except Exception:
        return False


def resize_char(raw: bytes, dst: Path) -> bool:
    try:
        with Image.open(io.BytesIO(raw)) as im:
            rgba = im.convert("RGBA")
            scale = min(PSP_H / max(1, rgba.height), PSP_W / max(1, rgba.width))
            tw = max(1, min(PSP_W, round(rgba.width * scale)))
            th = max(1, min(PSP_H, round(rgba.height * scale)))
            if rgba.size != (tw, th):
                rgba = rgba.resize((tw, th), Image.Resampling.LANCZOS)
            rgba.save(dst, format="PNG", optimize=False)
        return True
    except Exception:
        return False


def build_audio(sound_npk: Path, key: bytes, out_bgm: Path, out_se: Path) -> Tuple[set[str], set[str]]:
    out_bgm.mkdir(parents=True, exist_ok=True)
    out_se.mkdir(parents=True, exist_ok=True)
    known_bgm: set[str] = set()
    known_se: set[str] = set()
    with npk3_extract.NpkArchive(sound_npk, key) as arc:
        for ent in arc.entries:
            norm = ent.path.lower()
            if not norm.endswith(".ogg"):
                continue
            astem = sq_compile.ascii_stem(Path(norm).stem, is_char=False)
            if not astem:
                continue
            if norm.startswith("media/sound/bgm/"):
                known_bgm.add(astem)
                dst = out_bgm / f"{astem}.ogg"
                if not dst.exists():
                    dst.write_bytes(arc.read(ent))
            elif norm.startswith("media/sound/se/"):
                known_se.add(astem)
                dst = out_se / f"{astem}.ogg"
                if not dst.exists():
                    dst.write_bytes(arc.read(ent))
    return known_bgm, known_se


def scan_voices(voice_npk: Path, key: bytes) -> set[str]:
    known: set[str] = set()
    if not voice_npk.is_file():
        return known
    with npk3_extract.NpkArchive(voice_npk, key) as arc:
        for ent in arc.entries:
            norm = ent.path.lower()
            if norm.endswith(".ogg") and norm.startswith("media/voice/"):
                known.add(os.path.splitext(norm[len("media/voice/") :])[0])
    return known


def build_voices(
    voice_npk: Path,
    key: bytes,
    out_pak: Path,
    tmp_dir: Optional[Path] = None,
    progress_cb: Optional[Callable[[int, int], None]] = None,
) -> set[str]:
    """Stream voice.npk directly into a single LRPK v1 voice.pak (zero temp files!)."""
    del tmp_dir
    known: set[str] = set()
    if not voice_npk.is_file():
        return known

    out_pak.parent.mkdir(parents=True, exist_ok=True)
    with npk3_extract.NpkArchive(voice_npk, key) as arc:
        voice_entries: List[Tuple[str, str, npk3_extract.NpkEntry]] = []
        for ent in arc.entries:
            norm = ent.path.lower()
            if not norm.endswith(".ogg") or not norm.startswith("media/voice/"):
                continue
            stem_slash = os.path.splitext(norm[len("media/voice/") :])[0]
            known.add(stem_slash)
            flat_stem = stem_slash.replace("/", "_").lower()
            voice_entries.append((flat_stem, stem_slash, ent))

        if out_pak.exists():
            return known

        voice_entries.sort(key=lambda item: item[0])
        total = len(voice_entries)
        tmp_pak = out_pak.with_suffix(out_pak.suffix + ".tmp")
        index: List[Tuple[str, int, int]] = []
        seen: set[str] = set()
        try:
            with tmp_pak.open("wb", buffering=4 * 1024 * 1024) as dst_fp:
                dst_fp.write(b"\x00" * pack_pak.HEADER_SIZE)
                for i, (flat_stem, _, ent) in enumerate(voice_entries, 1):
                    if not flat_stem or flat_stem in seen or len(flat_stem.encode("utf-8")) > 255:
                        continue
                    data = arc.read(ent)
                    if not data:
                        continue
                    seen.add(flat_stem)
                    off = dst_fp.tell()
                    dst_fp.write(data)
                    index.append((flat_stem, off, len(data)))
                    if progress_cb is not None and (i % 500 == 0 or i == total):
                        progress_cb(i, total)
                pack_pak._write_index_and_header(dst_fp, index)
            tmp_pak.replace(out_pak)
        finally:
            tmp_pak.unlink(missing_ok=True)

    return known


def build_images(
    cg_npk: Path,
    key: bytes,
    out_bg: Path,
    out_char: Path,
    workers: int,
    progress_cb: Optional[Callable[[int, int], None]] = None,
) -> Tuple[set[str], set[str], set[str]]:
    out_bg.mkdir(parents=True, exist_ok=True)
    out_char.mkdir(parents=True, exist_ok=True)
    known_bgs: set[str] = set()
    known_cgs: set[str] = set()
    known_sts: set[str] = set()
    scheduled_bg: set[str] = set()
    scheduled_st: set[str] = set()

    with npk3_extract.NpkArchive(cg_npk, key) as arc:
        bg_jobs: List[Tuple[npk3_extract.NpkEntry, Path]] = []
        st_jobs: List[Tuple[npk3_extract.NpkEntry, Path]] = []
        fx_crt_ent: Optional[npk3_extract.NpkEntry] = None
        fx_load_ent: Optional[npk3_extract.NpkEntry] = None
        for ent in arc.entries:
            norm = ent.path.lower()
            if not norm.endswith((".png", ".jpg")):
                continue
            raw_stem = Path(norm).stem.lower()
            if norm == "media/cg/ef/efgaゲーム画面ロード.png":
                fx_load_ent = ent
                continue
            if norm == "media/cg/ef/effiテレビ画面用効果フィルター.png":
                fx_crt_ent = ent
                continue
            if norm.startswith("media/cg/bg/") or (
                norm.startswith("media/cg/ef/") and raw_stem.startswith("efbg")
            ):
                astem = sq_compile.ascii_stem(raw_stem, is_char=False)
                if not astem:
                    continue
                known_bgs.add(astem)
                dst = out_bg / f"{astem}.png"
                if astem not in scheduled_bg and not dst.exists():
                    scheduled_bg.add(astem)
                    bg_jobs.append((ent, dst))
            elif norm.startswith("media/cg/ev/"):
                astem = sq_compile.ascii_stem(raw_stem, is_char=False)
                if not astem:
                    continue
                known_cgs.add(astem)
                dst = out_bg / f"{astem}.png"
                if astem not in scheduled_bg and not dst.exists():
                    scheduled_bg.add(astem)
                    bg_jobs.append((ent, dst))
            elif norm.startswith(("media/cg/st/1/", "media/cg/bu/1/", "media/cg/fu/1/")):
                # Take /1/ daylight sprites so /2/ & /3/ sunset/night tints don't overwrite them (3x faster!).
                astem = sq_compile.ascii_stem(raw_stem, is_char=True)
                if not astem:
                    continue
                known_sts.add(astem)
                dst = out_char / f"{astem}.png"
                if astem not in scheduled_st and not dst.exists():
                    scheduled_st.add(astem)
                    st_jobs.append((ent, dst))

        total_jobs = len(bg_jobs) + len(st_jobs)
        done_jobs = 0
        batch_sz = 64

        def _run_batched(jobs: List[Tuple[npk3_extract.NpkEntry, Path]], fn) -> None:
            nonlocal done_jobs
            with ThreadPoolExecutor(max_workers=workers) as ex:
                for start in range(0, len(jobs), batch_sz):
                    chunk = jobs[start : start + batch_sz]
                    futs = [ex.submit(fn, arc.read(ent), dst) for ent, dst in chunk]
                    for f in futs:
                        f.result()
                    done_jobs += len(chunk)
                    if progress_cb is not None and total_jobs > 0:
                        progress_cb(done_jobs, total_jobs)

        print(f"Converting {len(bg_jobs)} BGs/CGs and {len(st_jobs)} sprites ({workers} threads)...")
        _run_batched(bg_jobs, resize_bg)
        _run_batched(st_jobs, resize_char)
        if fx_load_ent is not None and not (out_bg / "fx_loading.png").exists():
            resize_bg(arc.read(fx_load_ent), out_bg / "fx_loading.png")
        if fx_crt_ent is not None and not (out_bg / "fx_crt.png").exists():
            build_fx_crt(arc.read(fx_crt_ent), out_bg / "fx_crt.png")

    return known_bgs, known_cgs, known_sts


def build_scripts(
    script_npk: Path,
    key: bytes,
    out_scripts: Path,
    valid_bgs: set[str],
    valid_cgs: set[str],
    valid_sts: set[str],
    valid_bgms: set[str],
    valid_ses: set[str],
    valid_voices: set[str],
) -> dict:
    out_scripts.mkdir(parents=True, exist_ok=True)
    totals = {"scenes": 0, "lines": 0, "voices": 0, "bgs": 0, "cgs": 0, "bgms": 0, "choices": 0, "jumps": 0}
    order: List[str] = []

    with npk3_extract.NpkArchive(script_npk, key) as arc:
        nut_entries = sorted(
            (
                e
                for e in arc.entries
                if e.path.lower().startswith("media/script/nut/")
                and e.path.lower().endswith(".nut")
                and Path(e.path).stem.isascii()
                and not Path(e.path).stem.lower().startswith(("0_", "_", "zdbg"))
            ),
            key=lambda e: Path(e.path).stem.lower(),
        )
        valid_scene_set = {Path(e.path).stem.lower() for e in nut_entries}
        for ent in nut_entries:
            stem = Path(ent.path).stem.lower()
            nut_fn = sq_compile.parse_nut(arc.read(ent))
            lang_path = f"media/script/lang/en/{stem}.nut"
            lang_map = (
                sq_compile.extract_lang_map(sq_compile.parse_nut(arc.read(lang_path)))
                if arc.has(lang_path)
                else {}
            )
            blob, st = sq_compile.compile_scene(
                stem,
                nut_fn,
                lang_map,
                valid_bgs,
                valid_cgs,
                valid_sts,
                valid_bgms,
                valid_ses,
                valid_voices,
                fallback_next="",
                valid_scenes=valid_scene_set,
            )
            (out_scripts / f"{stem}.lrvn").write_bytes(blob)
            order.append(stem)
            totals["scenes"] += 1
            for k in ("lines", "voices", "bgs", "cgs", "bgms", "choices", "jumps"):
                totals[k] += st[k]

    (out_scripts / "order.txt").write_text("\n".join(order) + "\n", encoding="utf-8")

    # Export reactive meta/menu dialogue lines (z92/0000010a01..0000200a02) directly from the user's
    # lang/en/_system.nut into data/meta_lines.txt so ZERO copyrighted text is bundled in the repo.
    meta_lines_path = out_scripts.parent / "meta_lines.txt"
    with npk3_extract.NpkArchive(script_npk, key) as arc:
        if arc.has("media/script/lang/en/_system.nut"):
            sys_fn = sq_compile.parse_nut(arc.read("media/script/lang/en/_system.nut"))
            rows: List[str] = []
            lits = sys_fn.literals
            for i, val in enumerate(lits):
                if isinstance(val, str) and val.startswith("z92/") and i + 1 < len(lits):
                    nxt_val = lits[i + 1]
                    if isinstance(nxt_val, str) and not nxt_val.startswith("z92/"):
                        clean = nxt_val.replace("\r\n", " ").replace("\r", " ").replace("\n", " ").strip()
                        key_flat = val.replace("/", "_").lower()
                        rows.append(f"{key_flat}\t{clean}")
            if rows:
                meta_lines_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
                print(f"    Exported {len(rows)} meta reaction lines -> {meta_lines_path.name}")
    return totals


def main() -> int:
    ap = argparse.ArgumentParser(description="Build Totono PSP/PC data pack (HDD-friendly).")
    ap.add_argument("--game-dir", type=Path, required=True, help="Path containing *.npk archives")
    ap.add_argument("--work", type=Path, required=True, help="Output work dir (creates psp_data/)")
    ap.add_argument("--no-voices", action="store_true")
    ap.add_argument("--scripts-only", action="store_true", help="Recompile only scripts/*.lrvn without touching media or saves")
    ap.add_argument("--out-scripts", type=Path, default=None, help="Target scripts/ directory when using --scripts-only")
    ap.add_argument("--workers", type=int, default=max(2, os.cpu_count() or 4))
    args = ap.parse_args()

    out = args.work / "psp_data"
    out.mkdir(parents=True, exist_ok=True)

    edition, key = npk3_extract.detect_totono_key(args.game_dir / "script.npk")
    print(f"Detected You and Me and Her ({edition}) NPK3 archive.")

    t0 = time.time()
    if args.scripts_only:
        known_bgm: set[str] = set()
        known_se: set[str] = set()
        with npk3_extract.NpkArchive(args.game_dir / "sound.npk", key) as arc:
            for ent in arc.entries:
                norm = ent.path.lower()
                if not norm.endswith(".ogg"):
                    continue
                astem = sq_compile.ascii_stem(Path(norm).stem, is_char=False)
                if not astem:
                    continue
                if norm.startswith("media/sound/bgm/"):
                    known_bgm.add(astem)
                elif norm.startswith("media/sound/se/"):
                    known_se.add(astem)
        known_voices = scan_voices(args.game_dir / "voice.npk", key)
        target_scripts = args.out_scripts or (out / "scripts")
        target_scripts.mkdir(parents=True, exist_ok=True)
        target_bg = target_scripts.parent / "bg"
        known_bgs: set[str] = set()
        known_cgs: set[str] = set()
        known_sts: set[str] = set()
        fx_load_ent: Optional[npk3_extract.NpkEntry] = None
        fx_crt_ent: Optional[npk3_extract.NpkEntry] = None
        with npk3_extract.NpkArchive(args.game_dir / "cg.npk", key) as arc:
            for ent in arc.entries:
                norm = ent.path.lower().replace("\\", "/")
                if not norm.endswith((".png", ".jpg")):
                    continue
                if norm == "media/cg/ef/efgaゲーム画面ロード.png":
                    fx_load_ent = ent
                    continue
                if norm == "media/cg/ef/effiテレビ画面用効果フィルター.png":
                    fx_crt_ent = ent
                    continue
                raw_stem = Path(norm).stem
                if norm.startswith("media/cg/bg/") or (
                    norm.startswith("media/cg/ef/") and raw_stem.startswith("efbg")
                ) or "/bg/" in norm:
                    known_bgs.add(sq_compile.ascii_stem(raw_stem, is_char=False))
                elif "/st/" in norm or "/bu/" in norm or "/fu/" in norm:
                    known_sts.add(sq_compile.ascii_stem(raw_stem, is_char=True))
                elif "/ev/" in norm:
                    known_cgs.add(sq_compile.ascii_stem(raw_stem, is_char=False))
            if target_bg.is_dir():
                if fx_load_ent is not None and not (target_bg / "fx_loading.png").exists():
                    resize_bg(arc.read(fx_load_ent), target_bg / "fx_loading.png")
                if fx_crt_ent is not None and not (target_bg / "fx_crt.png").exists():
                    build_fx_crt(arc.read(fx_crt_ent), target_bg / "fx_crt.png")
        print(f"Recompiling script.npk -> {target_scripts} ...")
        totals = build_scripts(
            args.game_dir / "script.npk", key, target_scripts,
            known_bgs, known_cgs, known_sts, known_bgm, known_se, known_voices,
        )
        print(f"SCRIPTS DONE in {time.time() - t0:.1f}s -> {target_scripts}")
        print(totals)
        return 0
    print("1/4 Extracting audio (sound.npk -> bgm/ + se/)...")
    known_bgm, known_se = build_audio(args.game_dir / "sound.npk", key, out / "bgm", out / "se")
    print(f"    BGM={len(known_bgm)}, SE={len(known_se)} ({time.time() - t0:.1f}s)")

    print("2/4 Packing voices (voice.npk -> voice.pak)...")
    if not args.no_voices:
        known_voices = build_voices(args.game_dir / "voice.npk", key, out / "voice.pak")
    else:
        known_voices = scan_voices(args.game_dir / "voice.npk", key)
    print(f"    Voices={len(known_voices)} ({time.time() - t0:.1f}s)")

    print("3/4 Converting cg.npk (BGs, CGs & sprites -> 480x272)...")
    known_bgs, known_cgs, known_sts = build_images(
        args.game_dir / "cg.npk", key, out / "bg", out / "char", args.workers
    )
    print(
        f"    BGs={len(known_bgs)}, CGs={len(known_cgs)}, Sprites={len(known_sts)} ({time.time() - t0:.1f}s)"
    )

    print("4/4 Compiling script.npk (Squirrel RIQS -> LRVN v1)...")
    totals = build_scripts(
        args.game_dir / "script.npk",
        key,
        out / "scripts",
        known_bgs,
        known_cgs,
        known_sts,
        known_bgm,
        known_se,
        known_voices,
    )
    print(f"DONE in {time.time() - t0:.1f}s -> {out}")
    print(totals)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
