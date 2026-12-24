#!/usr/bin/env python3
"""You Me and Luminous Setup — GUI & CLI converter for You and Me and Her (PSP, Linux & Windows).

Converts the user's own legally obtained PC copy of You and Me and Her (Nitroplus NPK3:
pac/script.npk, pac/cg.npk, pac/sound.npk, pac/voice.npk, optional pac/vo.ypf) into a compact
~1.1 GB PSP/PC-ready data/ folder running on the You Me and Luminous engine.
Zero external decoders (no Mono, no ffmpeg) — 100% pure Python + Pillow!
Zero copyrighted game assets are included, bundled, or uploaded.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import ssl
import string
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from typing import Callable, Optional
from urllib.request import Request, urlopen

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

APP_VERSION = "0.1.3"
GITHUB_REPO = "nikita-crt/YouMeAndLuminous"
RELEASES_API_URL = f"https://api.github.com/repos/{GITHUB_REPO}/releases/latest"
RELEASES_PAGE_URL = f"https://github.com/{GITHUB_REPO}/releases"
GAME_FOLDER_NAME = "YouMeAndLuminous"


def _make_ssl_context() -> ssl.SSLContext:
    try:
        import certifi
        return ssl.create_default_context(cafile=certifi.where())
    except Exception:
        return ssl.create_default_context()


def _parse_version(tag: str) -> tuple[int, ...]:
    nums = []
    for part in tag.lstrip("vV").split("."):
        try:
            nums.append(int(part))
        except ValueError:
            break
    return tuple(nums) or (0,)


def check_latest_release(timeout: float = 8.0) -> Optional[dict]:
    req = Request(RELEASES_API_URL, headers={"User-Agent": f"YouMeAndLuminousSetup/{APP_VERSION}"})
    with urlopen(req, timeout=timeout, context=_make_ssl_context()) as resp:
        return json.loads(resp.read().decode("utf-8"))


def resource_dir() -> Path:
    if hasattr(sys, "_MEIPASS"):
        return Path(sys._MEIPASS)
    return Path(__file__).resolve().parent.parent


def app_dir() -> Path:
    env_dir = os.environ.get("LUMINOUS_PROHIBITED_APP_DIR")
    if env_dir:
        return Path(env_dir)
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent.parent


def find_player_binary() -> Optional[Path]:
    exe = "YouMeAndLuminous.exe" if os.name == "nt" else "YouMeAndLuminous"
    for cand in (
        app_dir() / "pc_bin" / exe,
        app_dir() / exe,
        Path(__file__).resolve().parent.parent / "build" / exe,
    ):
        if cand.is_file():
            return cand
    return None


def _pac_dir(game_dir: Path) -> Path:
    if (game_dir / "pac").is_dir():
        return game_dir / "pac"
    return game_dir


def validate_game_dir(game_dir: Path) -> tuple[bool, list[str], dict[str, bool]]:
    pac = _pac_dir(game_dir)
    required = {
        "script.npk": (pac / "script.npk").is_file(),
        "cg.npk": (pac / "cg.npk").is_file(),
        "sound.npk": (pac / "sound.npk").is_file(),
        "voice.npk": (pac / "voice.npk").is_file(),
    }
    optional = {
        "vo.ypf": (pac / "vo.ypf").is_file(),
    }
    missing = [k for k, ok in required.items() if not ok]
    return (len(missing) == 0), missing, {**required, **optional}


def _is_psp_root(path: Path) -> bool:
    return (path / "PSP").is_dir() and (
        (path / "PSP" / "GAME").is_dir()
        or (path / "MEMSTICK.IND").is_file()
        or (path / "MSTK_PRO.IND").is_file()
    )


def detect_psp_roots() -> list[Path]:
    found: list[Path] = []
    if os.name == "nt":
        for letter in string.ascii_uppercase:
            root = Path(f"{letter}:\\")
            if root.exists() and _is_psp_root(root):
                found.append(root)
    else:
        for base in (Path("/run/media"), Path("/media"), Path("/mnt")):
            if not base.is_dir():
                continue
            for child in base.iterdir():
                if _is_psp_root(child):
                    found.append(child)
                elif child.is_dir():
                    try:
                        for sub in child.iterdir():
                            if _is_psp_root(sub):
                                found.append(sub)
                    except PermissionError:
                        pass
    return found


def resolve_install_target(raw_path: Path) -> tuple[Path, bool]:
    # Never confuse a PSP drive whose label happens to be "PSP" with the inner PSP/ folder!
    if _is_psp_root(raw_path):
        return raw_path / "PSP" / "GAME" / GAME_FOLDER_NAME, True
    if raw_path.name.upper() == "GAME" and _is_psp_root(raw_path.parent):
        return raw_path.parent / "PSP" / "GAME" / GAME_FOLDER_NAME, True
    if raw_path.parent.name.upper() == "GAME" and _is_psp_root(raw_path.parent.parent):
        return raw_path.parent.parent / "PSP" / "GAME" / raw_path.name, True
    if raw_path.name.upper() == "PSP" and (raw_path / "GAME").is_dir():
        return raw_path / "GAME" / GAME_FOLDER_NAME, True
    if raw_path.name.upper() == "GAME" and raw_path.parent.name.upper() == "PSP":
        return raw_path / GAME_FOLDER_NAME, True
    is_psp = any(p.name.upper() == "PSP" for p in raw_path.parents)
    return raw_path, is_psp


def _count_files(directory: Path, exts: tuple[str, ...]) -> int:
    if not directory.is_dir():
        return 0
    return sum(1 for p in directory.iterdir() if p.is_file() and p.suffix.lower() in exts)


def _read_lrpk_count(pak_path: Path) -> Optional[int]:
    if not pak_path.is_file():
        return None
    try:
        with pak_path.open("rb") as f:
            hdr = f.read(24)
        if len(hdr) < 24 or hdr[:4] != b"LRPK":
            return None
        return struct.unpack_from("<I", hdr, 8)[0]
    except Exception:
        return None


def diagnose_install(target_dir: Path) -> list[tuple[str, str, str]]:
    data_dir = target_dir / "data"
    checks: list[tuple[str, str, str]] = []
    eboot = target_dir / "EBOOT.PBP"
    checks.append(("OK" if eboot.is_file() else "MISS", "EBOOT.PBP (PSP)",
                   f"Found ({eboot.stat().st_size / 1048576:.1f} MB)" if eboot.is_file() else "Not found (optional for PC play)"))
    sc_n = _count_files(data_dir / "scripts", (".lrvn",))
    checks.append(("OK" if sc_n >= 450 else "WARN", "Story scripts", f"{sc_n} compiled .lrvn scenes"))
    bg_n = _count_files(data_dir / "bg", (".png",))
    checks.append(("OK" if bg_n >= 1700 else "WARN", "Backgrounds & CGs", f"{bg_n} images in data/bg/"))
    ch_n = _count_files(data_dir / "char", (".png",))
    checks.append(("OK" if ch_n >= 750 else "WARN", "Character sprites", f"{ch_n} sprites in data/char/"))
    bgm_n = _count_files(data_dir / "bgm", (".ogg",))
    se_n = _count_files(data_dir / "se", (".ogg",))
    checks.append(("OK" if bgm_n >= 20 else "WARN", "BGM & SFX audio", f"{bgm_n} music tracks · {se_n} SFX"))
    vc = _read_lrpk_count(data_dir / "voice.pak")
    checks.append(("OK" if (vc and vc >= 9000) else "WARN", "Voices (voice.pak)",
                   f"{vc:,} lines packed" if vc else "Not installed (optional)"))
    return checks


def run_conversion(
    game_dir: Path,
    out_dir: Path,
    include_voices: bool,
    log: Callable[[str], None],
    progress: Callable[[float, str], None],
) -> Path:
    ok, missing, _ = validate_game_dir(game_dir)
    if not ok:
        raise FileNotFoundError("Missing required files: " + ", ".join(missing))

    pac = _pac_dir(game_dir)
    target, is_psp = resolve_install_target(out_dir)
    target.mkdir(parents=True, exist_ok=True)
    log(f"Target folder: {target} ({'PSP layout' if is_psp else 'PC layout'})")

    import build_totono_data as bed
    import ypf_extract

    stage_root = Path(tempfile.mkdtemp(prefix="luminous_dead_")) if is_psp else target
    try:
        data_out = stage_root / "data" if is_psp else target / "data"
        tmp = stage_root / "_tmp_eu"
        data_out.mkdir(parents=True, exist_ok=True)
        tmp.mkdir(parents=True, exist_ok=True)
        workers = max(2, os.cpu_count() or 4)

        progress(0.08, "Extracting sound.npk & voice.npk audio...")
        known_bgm = bed.build_audio(pac / "sound.npk", data_out / "bgm")
        known_se = bed.build_audio(pac / "voice.npk", data_out / "se")
        log(f"Ready: {len(known_bgm)} BGM tracks, {len(known_se)} SFX.")

        known_voices: set[str] = set()
        if include_voices and (pac / "vo.ypf").is_file():
            progress(0.22, "Packing vo.ypf -> voice.pak (~9,446 voices)...")
            known_voices = bed.build_voices(pac / "vo.ypf", data_out / "voice.pak", tmp)
            log(f"Packed {len(known_voices)} voice lines into voice.pak.")
        elif (pac / "vo.ypf").is_file():
            vo = ypf_extract.YpfArchive(pac / "vo.ypf")
            known_voices = {Path(e.name.replace("\\", "/")).stem.lower() for e in vo.entries if e.name.lower().endswith(".ogg")}

        progress(0.48, "Converting cg.npk (BGs, CGs & sprites)...")
        known_bgs, known_chars = bed.build_images(pac / "cg.npk", data_out / "bg", data_out / "char", workers)
        log(f"Ready: {len(known_bgs)} backgrounds/CGs, {len(known_chars)} character sprites.")

        progress(0.80, "Compiling script.npk YSTB scripts...")
        st = bed.build_scripts(pac / "script.npk", data_out / "scripts", known_bgs, known_chars, known_bgm, known_se, known_voices)
        log(f"Compiled {st['scenarios']} scenes ({st['lines']} lines, {st['voices']} voiced, {st['bgm']} BGM cues).")

        shutil.rmtree(tmp, ignore_errors=True)

        if is_psp:
            progress(0.90, "Copying data/ to PSP (sequential)...")
            dest_data = target / "data"
            for item in sorted(data_out.rglob("*")):
                rel = item.relative_to(data_out)
                dst = dest_data / rel
                if item.is_dir():
                    dst.mkdir(parents=True, exist_ok=True)
                else:
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(item, dst)

        player = find_player_binary()
        if player and not is_psp:
            dst_player = target / player.name
            if dst_player.resolve() != player.resolve():
                shutil.copy2(player, dst_player)
                if os.name == "nt":
                    for dll in player.parent.glob("*.dll"):
                        shutil.copy2(dll, target / dll.name)
            log(f"Copied PC player: {dst_player.name}")

        eboot = app_dir() / "EBOOT.PBP"
        if is_psp and eboot.is_file():
            shutil.copy2(eboot, target / "EBOOT.PBP")
            log("Installed EBOOT.PBP")

        progress(1.0, "Done!")
        return target
    finally:
        if is_psp:
            shutil.rmtree(stage_root, ignore_errors=True)


def open_folder(path: Path) -> None:
    if os.name == "nt":
        os.startfile(str(path))  # type: ignore[attr-defined]
    elif sys.platform == "darwin":
        subprocess.Popen(["open", str(path)])
    else:
        subprocess.Popen(["xdg-open", str(path)])


def launch_gui() -> int:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    # Dead Ash (You and Me and Her) palette
    BG = "#080B12"
    PANEL = "#101724"
    HEADER = "#1C2E48"
    HEADER_BTN = "#274166"
    TEXT = "#EEF6FF"
    MUTED = "#A6C2DF"
    MINT = "#8FD8C2"
    ACCENT = "#3878B8"

    root = tk.Tk()
    root.title(f"You Me and Luminous Setup v{APP_VERSION} — You and Me and Her PSP & PC")
    root.geometry("690x560")
    root.minsize(640, 520)
    root.configure(bg=BG)

    header = tk.Frame(root, bg=HEADER, height=74)
    header.pack(fill="x")
    header.pack_propagate(False)

    logo_img = None
    logo_path = resource_dir() / "logo_120.png"
    if not logo_path.is_file():
        logo_path = resource_dir() / "assets" / "logo_120.png"
    if logo_path.is_file():
        try:
            from PIL import Image, ImageTk
            im = Image.open(logo_path).convert("RGBA").resize((56, 56), Image.Resampling.LANCZOS)
            logo_img = ImageTk.PhotoImage(im)
            tk.Label(header, image=logo_img, bg=HEADER).pack(side="left", padx=(14, 10), pady=8)
        except Exception:
            pass

    title_box = tk.Frame(header, bg=HEADER)
    title_box.pack(side="left", fill="y", pady=12)
    tk.Label(title_box, text=f"You Me and Luminous Setup  v{APP_VERSION}",
             font=("Segoe UI", 16, "bold"), fg="#FFFFFF", bg=HEADER).pack(anchor="w")
    tk.Label(title_box, text="You and Me and Her (Nitroplus NPK3)  ·  PSP, PPSSPP, Linux & Windows",
             font=("Segoe UI", 9), fg="#C8E2FA", bg=HEADER).pack(anchor="w")

    upd_btn = tk.Button(header, text="Check Updates", relief="flat", bg=HEADER_BTN, fg="#FFFFFF",
                        activebackground="#345685", activeforeground="#FFFFFF", padx=12, pady=5)
    upd_btn.pack(side="right", padx=14)

    body = tk.Frame(root, bg=BG, padx=20, pady=14)
    body.pack(fill="both", expand=True)

    game_var = tk.StringVar()
    out_var = tk.StringVar()
    voices_var = tk.BooleanVar(value=True)
    status_var = tk.StringVar(value="Select your You and Me and Her PC folder (containing pac/script.npk, cg.npk, sound.npk, voice.npk).")
    game_msg_var = tk.StringVar(value="")
    out_msg_var = tk.StringVar(value="")

    tk.Label(body, text="1. PC Game Folder (where pac/*.ypf live)",
             font=("Segoe UI", 10, "bold"), fg=TEXT, bg=BG).pack(anchor="w")
    r1 = tk.Frame(body, bg=BG)
    r1.pack(fill="x", pady=(3, 1))
    tk.Entry(r1, textvariable=game_var, font=("Segoe UI", 10), bg=PANEL, fg=TEXT,
             insertbackground=TEXT, relief="solid", bd=1).pack(side="left", fill="x", expand=True, ipady=3)
    tk.Button(r1, text="Browse...", width=10, bg=PANEL, fg=TEXT, activebackground=HEADER, activeforeground=TEXT,
              command=lambda: _pick_game()).pack(side="left", padx=(8, 0))
    tk.Label(body, textvariable=game_msg_var, font=("Segoe UI", 9), fg=MINT, bg=BG).pack(anchor="w", pady=(0, 8))

    tk.Label(body, text="2. Output Folder (auto-routes PSP drives into PSP/GAME/YouMeAndLuminous)",
             font=("Segoe UI", 10, "bold"), fg=TEXT, bg=BG).pack(anchor="w")
    r2 = tk.Frame(body, bg=BG)
    r2.pack(fill="x", pady=(3, 1))
    tk.Entry(r2, textvariable=out_var, font=("Segoe UI", 10), bg=PANEL, fg=TEXT,
             insertbackground=TEXT, relief="solid", bd=1).pack(side="left", fill="x", expand=True, ipady=3)
    tk.Button(r2, text="Detect PSP", bg="#2B6E4E", fg="#FFFFFF", relief="flat", padx=10,
              command=lambda: _detect_psp()).pack(side="left", padx=(8, 0))
    tk.Button(r2, text="Browse...", width=10, bg=PANEL, fg=TEXT, activebackground=HEADER, activeforeground=TEXT,
              command=lambda: _pick_out()).pack(side="left", padx=(6, 0))
    tk.Label(body, textvariable=out_msg_var, font=("Segoe UI", 9), fg=MINT, bg=BG).pack(anchor="w", pady=(0, 8))

    tk.Checkbutton(body, text="Include full voice acting (vo.ypf → voice.pak, ~716 MB)",
                   variable=voices_var, bg=BG, fg=TEXT, selectcolor=PANEL, activebackground=BG, activeforeground=TEXT,
                   font=("Segoe UI", 9)).pack(anchor="w", pady=(0, 8))

    bar = ttk.Progressbar(body, mode="determinate", maximum=100)
    bar.pack(fill="x", pady=(0, 4))
    tk.Label(body, textvariable=status_var, font=("Segoe UI", 9), fg=MUTED, bg=BG).pack(anchor="w")

    log_box = tk.Text(body, height=8, font=("Consolas", 9), bg=PANEL, fg=TEXT, relief="solid", bd=1)
    log_box.pack(fill="both", expand=True, pady=(6, 10))

    def log(msg: str) -> None:
        root.after(0, lambda: (log_box.insert("end", msg + "\n"), log_box.see("end")))

    def set_progress(frac: float, msg: str) -> None:
        root.after(0, lambda: (bar.configure(value=int(frac * 100)), status_var.set(msg)))

    def _update_game_msg(*_):
        raw = game_var.get().strip()
        if not raw:
            game_msg_var.set("")
            return
        ok, missing, info = validate_game_dir(Path(raw))
        if ok:
            extra = " + vo.ypf!" if info.get("vo.ypf") else "!"
            game_msg_var.set(f"All required .ypf archives found{extra}")
        else:
            game_msg_var.set("Missing: " + ", ".join(missing))

    def _update_out_msg(*_):
        raw = out_var.get().strip()
        if not raw:
            out_msg_var.set("")
            return
        target, is_psp = resolve_install_target(Path(raw))
        out_msg_var.set(f"{'PSP' if is_psp else 'PC'} target → {target}")

    game_var.trace_add("write", _update_game_msg)
    out_var.trace_add("write", _update_out_msg)

    def _pick_game():
        d = filedialog.askdirectory(title="Select You and Me and Her PC Game Folder")
        if d:
            game_var.set(d)

    def _pick_out():
        d = filedialog.askdirectory(title="Select Output Folder or PSP Drive")
        if d:
            out_var.set(d)

    def _detect_psp():
        roots = detect_psp_roots()
        if not roots:
            messagebox.showinfo("You Me and Luminous", "No PSP drive detected. Connect your PSP in USB Mode and try again.")
            return
        target = roots[0] / "PSP" / "GAME" / GAME_FOLDER_NAME
        out_var.set(str(target))
        log(f"PSP detected at {roots[0]} → {target}")

    def _show_check():
        raw = out_var.get().strip()
        if not raw:
            messagebox.showwarning("You Me and Luminous", "Select an Output / PSP folder first.")
            return
        target, _ = resolve_install_target(Path(raw))
        checks = diagnose_install(target)
        win = tk.Toplevel(root)
        win.title("You Me and Luminous — Check Install")
        win.geometry("560x390")
        win.configure(bg=BG)
        tk.Label(win, text=f"Target: {target}", font=("Segoe UI", 9, "bold"), fg=TEXT, bg=BG).pack(anchor="w", padx=16, pady=(12, 8))
        for status, title, detail in checks:
            row = tk.Frame(win, bg=PANEL, bd=1, relief="solid")
            row.pack(fill="x", padx=16, pady=3)
            badge_bg = "#2B6E4E" if status == "OK" else ("#B05C18" if status == "WARN" else "#9E2434")
            tk.Label(row, text=status, width=5, fg="#FFFFFF", bg=badge_bg, font=("Segoe UI", 9, "bold")).pack(side="left", fill="y")
            info = tk.Frame(row, bg=PANEL, padx=10, pady=6)
            info.pack(side="left", fill="x", expand=True)
            tk.Label(info, text=title, font=("Segoe UI", 10, "bold"), fg=TEXT, bg=PANEL).pack(anchor="w")
            tk.Label(info, text=detail, font=("Segoe UI", 9), fg=MUTED, bg=PANEL).pack(anchor="w")
        tk.Button(win, text="Close", command=win.destroy, bg=PANEL, fg=TEXT, padx=16, pady=4).pack(pady=12)

    def _on_check_updates():
        def work():
            try:
                rel = check_latest_release()
                tag = rel.get("tag_name", "")
                if _parse_version(tag) > _parse_version(APP_VERSION):
                    root.after(0, lambda: messagebox.showinfo(
                        "Update Available",
                        f"You Me and Luminous {tag} is available!\nOpen: {RELEASES_PAGE_URL}"))
                else:
                    root.after(0, lambda: upd_btn.configure(text="Up to date!"))
            except Exception as e:
                root.after(0, lambda: messagebox.showerror("Update Check", str(e)))
        threading.Thread(target=work, daemon=True).start()

    upd_btn.configure(command=_on_check_updates)

    btns = tk.Frame(body, bg=BG)
    btns.pack(fill="x")
    go_btn = tk.Button(btns, text="Convert & Prepare", bg=ACCENT, fg="#FFFFFF", relief="flat",
                       activebackground="#4A8ED4", activeforeground="#FFFFFF",
                       font=("Segoe UI", 10, "bold"), padx=16, pady=7)
    go_btn.pack(side="left")
    tk.Button(btns, text="Check Install", bg=PANEL, fg=TEXT, padx=12, pady=7, command=_show_check).pack(side="left", padx=(8, 0))
    tk.Button(btns, text="Open Folder", bg=PANEL, fg=TEXT, padx=12, pady=7,
              command=lambda: out_var.get().strip() and open_folder(resolve_install_target(Path(out_var.get().strip()))[0])).pack(side="right")

    def _play_pc():
        raw = out_var.get().strip()
        if not raw:
            return
        target, _ = resolve_install_target(Path(raw))
        exe = target / ("YouMeAndLuminous.exe" if os.name == "nt" else "YouMeAndLuminous")
        if not exe.is_file():
            exe = find_player_binary() or exe
        if exe.is_file():
            subprocess.Popen([str(exe)], cwd=str(target))
        else:
            messagebox.showwarning("You Me and Luminous", f"Player binary not found in {target}")

    tk.Button(btns, text="Play on PC", bg="#2B6E4E", fg="#FFFFFF", relief="flat",
              padx=12, pady=7, command=_play_pc).pack(side="right", padx=(0, 8))

    def _start():
        gp = game_var.get().strip()
        op = out_var.get().strip()
        if not gp or not op:
            messagebox.showwarning("You Me and Luminous", "Please choose both a PC game folder and an output folder.")
            return
        go_btn.configure(state="disabled")

        def work():
            try:
                target = run_conversion(Path(gp), Path(op), voices_var.get(), log, set_progress)
                root.after(0, lambda: messagebox.showinfo("You Me and Luminous", f"Done! Ready in:\n{target}"))
            except Exception as e:
                log(f"ERROR: {e}")
                root.after(0, lambda: (status_var.set(f"Error: {e}"), messagebox.showerror("Error", str(e))))
            finally:
                root.after(0, lambda: go_btn.configure(state="normal"))

        threading.Thread(target=work, daemon=True).start()

    go_btn.configure(command=_start)

    tk.Label(root, text="No game files are included or uploaded  ·  You Me and Luminous is open-source (MIT)",
             font=("Segoe UI", 8), fg=MUTED, bg=BG).pack(pady=(0, 8))

    root.mainloop()
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="You Me and Luminous GUI/CLI Setup Tool (You and Me and Her)")
    parser.add_argument("--game-dir", type=Path, help="Path to You and Me and Her PC folder")
    parser.add_argument("--out", type=Path, help="Output folder or PSP drive")
    parser.add_argument("--no-voices", action="store_true", help="Skip voice.pak conversion")
    args = parser.parse_args()
    if args.game_dir and args.out:
        run_conversion(args.game_dir, args.out, not args.no_voices, print,
                       lambda f, m: print(f"[{int(f*100):3d}%] {m}"))
        return 0
    return launch_gui()


if __name__ == "__main__":
    raise SystemExit(main())
