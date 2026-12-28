#!/usr/bin/env python3
"""Convert PC opening/extra videos into PSP-optimized MPEG-1 (video.mpg + audio.ogg + meta.txt).

Format:
  - video.mpg : 320x180 @ 24fps, mpeg1video, 500k (max 650k), -bf 0 (zero B-frames for low PSP RAM/CPU)
  - audio.ogg : 44.1 kHz stereo Vorbis (-q:a 3), streamed via SDL2_mixer
  - meta.txt  : fps=24 / frames=<N> / format=mpeg1

~14x smaller than LRMV v1 zlib-RGB565 (~7-9 MB for a full 2-minute opening!).
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Callable, Optional


def find_ffmpeg() -> Optional[str]:
    return shutil.which("ffmpeg")


def _probe_frames(video_path: Path, fps: int = 24) -> int:
    ffprobe = shutil.which("ffprobe")
    if ffprobe:
        try:
            out = subprocess.check_output(
                [ffprobe, "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(video_path)],
                stderr=subprocess.DEVNULL,
                text=True,
                timeout=15,
            ).strip()
            dur = float(out)
            if dur > 0:
                return max(1, round(dur * fps))
        except Exception:
            pass
    return 0


def convert_to_mpeg1(
    src_video: Path,
    out_dir: Path,
    width: int = 320,
    height: int = 180,
    fps: int = 24,
    bitrate: str = "500k",
    maxrate: str = "650k",
    log: Optional[Callable[[str], None]] = None,
) -> bool:
    ffmpeg = find_ffmpeg()
    if not ffmpeg:
        if log:
            log("ERROR: ffmpeg not found in PATH — install ffmpeg to convert videos.")
        return False

    out_dir.mkdir(parents=True, exist_ok=True)
    mpg_path = out_dir / "video.mpg"
    ogg_path = out_dir / "audio.ogg"
    meta_path = out_dir / "meta.txt"
    tmp_mpg = out_dir / "video.mpg.tmp"
    tmp_ogg = out_dir / "audio.ogg.tmp"

    if log:
        log(f"Encoding {src_video.name} -> {out_dir.name}/video.mpg ({width}x{height} @ {fps}fps, {bitrate})...")

    try:
        subprocess.run(
            [
                ffmpeg, "-y", "-v", "error", "-i", str(src_video),
                "-vf", f"scale={width}:{height}:force_original_aspect_ratio=decrease,pad={width}:{height}:(ow-iw)/2:(oh-ih)/2,fps={fps}",
                "-an", "-c:v", "mpeg1video",
                "-b:v", bitrate, "-maxrate", maxrate, "-bufsize", "1835k",
                "-bf", "0", "-g", str(fps * 2), "-pix_fmt", "yuv420p",
                "-f", "mpeg", str(tmp_mpg),
            ],
            check=True,
        )
        # Extract audio track (optional — silent clips succeed cleanly without audio.ogg).
        has_audio = False
        try:
            r = subprocess.run(
                [
                    ffmpeg, "-y", "-v", "error", "-i", str(src_video),
                    "-vn", "-ar", "44100", "-ac", "2", "-c:a", "libvorbis", "-q:a", "3",
                    "-f", "ogg", str(tmp_ogg),
                ],
                check=False,
            )
            has_audio = r.returncode == 0 and tmp_ogg.is_file() and tmp_ogg.stat().st_size > 1024
        except Exception:
            has_audio = False

        tmp_mpg.replace(mpg_path)
        if has_audio:
            tmp_ogg.replace(ogg_path)
        else:
            tmp_ogg.unlink(missing_ok=True)
            ogg_path.unlink(missing_ok=True)

        frames = _probe_frames(mpg_path, fps=fps)
        meta_path.write_text(f"fps={fps}\nframes={frames}\nformat=mpeg1\n", encoding="utf-8")
        if log:
            mb = mpg_path.stat().st_size / 1048576
            amb = (ogg_path.stat().st_size / 1048576) if ogg_path.is_file() else 0.0
            log(f"  OK: {out_dir.name} ({mb:.1f} MB video + {amb:.1f} MB audio, {frames} frames)")
        return True
    except Exception as exc:
        if log:
            log(f"  ERROR converting {src_video.name}: {exc}")
        tmp_mpg.unlink(missing_ok=True)
        tmp_ogg.unlink(missing_ok=True)
        return False


def _pick_tmp_dir(base: Path) -> Path:
    for cand in (base, base.parent):
        try:
            if cand.is_dir() and shutil.disk_usage(cand).free > 500 * 1024 * 1024:
                return Path(tempfile.mkdtemp(prefix="luminous_vid_", dir=str(cand)))
        except Exception:
            pass
    return Path(tempfile.mkdtemp(prefix="luminous_vid_"))


def build_movies_for_game(
    game_slug: str,
    game_dir: Path,
    out_movies_dir: Path,
    log: Optional[Callable[[str], None]] = None,
) -> int:
    """Detect & convert opening/extra movies for any supported Luminous PC game copy."""
    slug = game_slug.lower()
    if not find_ffmpeg():
        if log:
            log("ffmpeg not found — skipping video conversion.")
        return 0

    out_movies_dir.mkdir(parents=True, exist_ok=True)
    converted = 0

    # YU-RIS games (raw MPEG-1 disguised as op.ypf / OP.ypf)
    if slug in ("luminousprohibited", "luminousagape", "luminousdead"):
        for cand in (
            game_dir / "pac" / "op.ypf",
            game_dir / "pac" / "OP.ypf",
            game_dir / "op.ypf",
            game_dir / "OP.ypf",
        ):
            if cand.is_file():
                if convert_to_mpeg1(cand, out_movies_dir / "opening", log=log):
                    converted += 1
                break
        return converted

    # Nitroplus NPK3 games (WMVs inside dx.npk)
    if slug in ("youmeandluminous", "luminousmuramasa"):
        dx_path = game_dir / "dx.npk"
        if not dx_path.is_file():
            dx_path = game_dir / "pac" / "dx.npk"
        if not dx_path.is_file():
            if log:
                log(f"dx.npk not found in {game_dir}")
            return 0
        script_npk = game_dir / "script.npk"
        if not script_npk.is_file():
            script_npk = game_dir / "pac" / "script.npk"

        tools_dir = Path(__file__).resolve().parent
        if str(tools_dir) not in sys.path:
            sys.path.insert(0, str(tools_dir))
        if hasattr(sys, "_MEIPASS") and sys._MEIPASS not in sys.path:
            sys.path.insert(0, sys._MEIPASS)
        import npk3_extract

        if slug == "youmeandluminous":
            _, key = npk3_extract.detect_totono_key(script_npk)
            wanted = [("media/dx/mv_op.wmv", "opening")]
        else:
            _, key = npk3_extract.detect_muramasa_key(script_npk)
            wanted = [
                ("media/dx/mvop.wmv", "opening"),
                ("media/dx/mvop02.wmv", "opening2"),
                ("media/dx/mvpv.wmv", "pv"),
            ]

        tmp_root = _pick_tmp_dir(out_movies_dir)
        try:
            with npk3_extract.NpkArchive(dx_path, key) as arc:
                for arc_path, movie_id in wanted:
                    if not arc.has(arc_path):
                        continue
                    tmp_wmv = tmp_root / f"{movie_id}.wmv"
                    if log:
                        log(f"Extracting {arc_path} from dx.npk...")
                    tmp_wmv.write_bytes(arc.read(arc_path))
                    if convert_to_mpeg1(tmp_wmv, out_movies_dir / movie_id, log=log):
                        converted += 1
                    tmp_wmv.unlink(missing_ok=True)
        finally:
            shutil.rmtree(tmp_root, ignore_errors=True)

    return converted


def main() -> int:
    ap = argparse.ArgumentParser(description="Convert PC game videos to PSP-optimized MPEG-1.")
    ap.add_argument("--game", required=True, help="Slug (YouMeAndLuminous, LuminousMuramasa, LuminousProhibited, LuminousAgape, LuminousDead)")
    ap.add_argument("--game-dir", type=Path, required=True, help="PC game folder")
    ap.add_argument("--out", type=Path, required=True, help="Output data/movies folder")
    args = ap.parse_args()
    n = build_movies_for_game(args.game, args.game_dir, args.out, log=print)
    print(f"Converted {n} movie(s) -> {args.out}")
    return 0 if n > 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
