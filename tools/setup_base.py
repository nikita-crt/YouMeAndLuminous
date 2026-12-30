"""Shared Python helpers for Luminous Series setup launchers and Luminous Hub."""

from __future__ import annotations

import ctypes
import json
import os
import shutil
import ssl
import string
import subprocess
import tempfile
from pathlib import Path
from typing import Callable, Optional
from urllib.request import Request, urlopen


def make_ssl_context() -> ssl.SSLContext:
    try:
        import certifi
        return ssl.create_default_context(cafile=certifi.where())
    except Exception:
        return ssl.create_default_context()


def parse_version(tag: str) -> tuple[int, ...]:
    nums: list[int] = []
    for part in tag.lstrip("vV").split("."):
        try:
            nums.append(int(part))
        except ValueError:
            break
    return tuple(nums) or (0,)


def enable_windows_dpi_awareness() -> None:
    """Enable crisp HiDPI rendering on Windows 10/11 before creating tk.Tk()."""
    if os.name != "nt":
        return
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(1)
    except Exception:
        try:
            ctypes.windll.user32.SetProcessDPIAware()
        except Exception:
            pass


def ui_fonts() -> tuple[str, str]:
    """Return (ui_sans_font, monospace_font) appropriate for Windows or Linux/macOS."""
    if os.name == "nt":
        return ("Segoe UI", "Consolas")
    return ("Noto Sans", "DejaVu Sans Mono")


def no_window_kwargs() -> dict:
    """Suppress flashing console windows for background subprocesses on Windows."""
    if os.name == "nt":
        return {"creationflags": getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)}
    return {}


def launch_player_env(exe: Path, app_root: Optional[Path] = None) -> dict[str, str]:
    """Build subprocess env so bundled Linux AppImage .so libs and Windows .dlls always resolve."""
    env = os.environ.copy()
    if os.name == "nt":
        cur_path = env.get("PATH", "")
        env["PATH"] = f"{exe.parent};{cur_path}" if cur_path else str(exe.parent)
    else:
        lib_dirs: list[str] = []
        for cand in (
            exe.parent.parent / "lib" / "player",
            exe.parent.parent.parent / "lib" / "player",
            (app_root.parent / "lib" / "player") if app_root is not None else None,
        ):
            if cand is not None and cand.is_dir():
                s = str(cand)
                if s not in lib_dirs:
                    lib_dirs.append(s)
        if lib_dirs:
            cur_ld = env.get("LD_LIBRARY_PATH", "")
            prefix = ":".join(lib_dirs)
            env["LD_LIBRARY_PATH"] = f"{prefix}:{cur_ld}" if cur_ld else prefix
    return env


def _launcher_config_path(slug: str) -> Path:
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA") or (Path.home() / "AppData" / "Roaming"))
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))
    return base / "LuminousSeries" / f"{slug}.json"


def load_launcher_config(slug: str) -> dict:
    p = _launcher_config_path(slug)
    try:
        if p.is_file():
            data = json.loads(p.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                return data
    except Exception:
        pass
    return {}


def save_launcher_config(slug: str, data: dict) -> None:
    p = _launcher_config_path(slug)
    try:
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    except Exception:
        pass


def is_psp_root(path: Path) -> bool:
    try:
        return (path / "PSP").is_dir() and (
            (path / "PSP" / "GAME").is_dir()
            or (path / "MEMSTICK.IND").is_file()
            or (path / "MSTK_PRO.IND").is_file()
        )
    except OSError:
        return False


def resolve_psp_game_dir(raw_path: Path) -> Path:
    """Resolve a user-selected PSP path to <root>/PSP/GAME even if the volume label is 'PSP'."""
    if is_psp_root(raw_path):
        return raw_path / "PSP" / "GAME"
    if raw_path.name.upper() == "GAME" and is_psp_root(raw_path.parent):
        return raw_path.parent / "PSP" / "GAME"
    if raw_path.name.upper() == "PSP" and (raw_path / "GAME").is_dir():
        return raw_path / "GAME"
    if raw_path.name.upper() == "GAME" and raw_path.parent.name.upper() == "PSP":
        return raw_path
    return raw_path


def detect_psp_roots() -> list[Path]:
    found: list[Path] = []
    if os.name == "nt":
        try:
            k32 = ctypes.windll.kernel32
            prev_mode = k32.SetErrorMode(0x0001 | 0x8000)
            mask = int(k32.GetLogicalDrives())
            try:
                for idx, letter in enumerate(string.ascii_uppercase):
                    if not (mask & (1 << idx)):
                        continue
                    drive = f"{letter}:\\"
                    dtype = int(k32.GetDriveTypeW(drive))
                    if dtype not in (2, 3):
                        continue
                    root = Path(drive)
                    if is_psp_root(root):
                        found.append(root)
            finally:
                k32.SetErrorMode(prev_mode)
            return found
        except Exception:
            for letter in string.ascii_uppercase:
                root = Path(f"{letter}:\\")
                try:
                    if root.exists() and is_psp_root(root):
                        found.append(root)
                except OSError:
                    pass
    else:
        for base in (Path("/run/media"), Path("/media"), Path("/mnt")):
            if not base.is_dir():
                continue
            try:
                children = list(base.iterdir())
            except PermissionError:
                continue
            for child in children:
                if is_psp_root(child):
                    found.append(child)
                elif child.is_dir():
                    try:
                        for sub in child.iterdir():
                            if is_psp_root(sub):
                                found.append(sub)
                    except PermissionError:
                        pass
    return found


def pick_stage_dir(preferred: Path, min_free_mb: int = 512) -> Path:
    """Stage conversion output next to the source game when it has enough free space."""
    min_bytes = min_free_mb * 1024 * 1024
    for cand in (preferred, preferred.parent):
        try:
            if cand.is_dir() and shutil.disk_usage(cand).free >= min_bytes:
                return Path(tempfile.mkdtemp(prefix="luminous_stage_", dir=str(cand)))
        except OSError:
            continue
    return Path(tempfile.mkdtemp(prefix="luminous_stage_"))


def download_asset(
    url: str,
    dst: Path,
    user_agent: str,
    progress_cb: Optional[Callable[[float, str], None]] = None,
) -> None:
    req = Request(url, headers={"User-Agent": user_agent})
    tmp = dst.with_name(dst.name + ".new")
    try:
        with urlopen(req, timeout=60.0, context=make_ssl_context()) as resp:
            total = int(resp.headers.get("Content-Length") or 0)
            done = 0
            with tmp.open("wb") as out:
                while True:
                    chunk = resp.read(256 * 1024)
                    if not chunk:
                        break
                    out.write(chunk)
                    done += len(chunk)
                    if progress_cb is not None and total > 0:
                        progress_cb(
                            min(1.0, done / total),
                            f"Downloading ({done / 1048576:.1f} / {total / 1048576:.1f} MB)...",
                        )
        if os.name != "nt":
            os.chmod(tmp, 0o755)
        os.replace(tmp, dst)
    except Exception:
        tmp.unlink(missing_ok=True)
        raise


def encode_psp_mpeg1(
    src_video: Path,
    out_dir: Path,
    width: int = 320,
    height: int = 180,
    fps: int = 24,
    bitrate: str = "500k",
) -> bool:
    """Encode a video to MPEG-1 (-bf 0 to keep PSP decode RAM/CPU low) plus audio.ogg."""
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        return False
    out_dir.mkdir(parents=True, exist_ok=True)
    tmp_mpg = out_dir / "video.mpg.tmp"
    tmp_ogg = out_dir / "audio.ogg.tmp"
    try:
        subprocess.run(
            [
                ffmpeg, "-y", "-v", "error", "-i", str(src_video),
                "-vf", f"scale={width}:{height}:force_original_aspect_ratio=decrease,pad={width}:{height}:(ow-iw)/2:(oh-ih)/2,fps={fps}",
                "-an", "-c:v", "mpeg1video",
                "-b:v", bitrate, "-maxrate", "650k", "-bufsize", "1835k",
                "-bf", "0", "-g", str(fps * 2), "-pix_fmt", "yuv420p",
                "-f", "mpeg", str(tmp_mpg),
            ],
            check=True,
            **no_window_kwargs(),
        )
        r = subprocess.run(
            [
                ffmpeg, "-y", "-v", "error", "-i", str(src_video),
                "-vn", "-ar", "44100", "-ac", "2", "-c:a", "libvorbis", "-q:a", "3",
                "-f", "ogg", str(tmp_ogg),
            ],
            check=False,
            **no_window_kwargs(),
        )
        tmp_mpg.replace(out_dir / "video.mpg")
        if r.returncode == 0 and tmp_ogg.is_file() and tmp_ogg.stat().st_size > 1024:
            tmp_ogg.replace(out_dir / "audio.ogg")
        else:
            tmp_ogg.unlink(missing_ok=True)
        (out_dir / "meta.txt").write_text(f"fps={fps}\nframes=0\nformat=mpeg1\n", encoding="utf-8")
        return True
    except Exception:
        tmp_mpg.unlink(missing_ok=True)
        tmp_ogg.unlink(missing_ok=True)
        return False


def load_game_configs(games_dir: Path) -> list[dict]:
    configs = []
    for path in sorted(games_dir.glob("*.json")):
        configs.append(json.loads(path.read_text(encoding="utf-8")))
    return configs


def render_desktop_entry(cfg: dict) -> str:
    """Render a Linux .desktop entry from a LuminousCore game config JSON."""
    slug = cfg["slug"]
    name = cfg.get("desktop_name") or f"{cfg['title']} Setup"
    comment = cfg.get("desktop_comment") or f"Install {cfg['game_name']} on PSP and PC (bring your own game data)"
    return (
        "[Desktop Entry]\n"
        "Type=Application\n"
        f"Name={name}\n"
        f"Comment={comment}\n"
        f"Exec={slug}Setup\n"
        f"Icon={slug.lower()}\n"
        "Categories=Game;\n"
        "Terminal=false\n"
    )
