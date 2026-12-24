<p align="center">
  <img src="docs/assets/you-me-and-luminous.png" width="120" alt="You Me and Luminous logo" />
</p>

<h1 align="center">You Me and Luminous</h1>

<p align="center">
  <b>PSP, PPSSPP, Linux &amp; Windows port of <i>You and Me and Her: A Love Story</i> (Totono, Nitroplus)</b><br/>
  Pure-Python NPK3 + Squirrel RIQS converter · Built on the <b>Luminous Series</b> C++17 / SDL2 engine
</p>

> [!CAUTION]
> **NO game assets, scripts, audio, images, or copyrighted content are included in this repository or its releases.**
> You must supply your own legally obtained PC copy of *You and Me and Her: A Love Story* (JAST USA or Steam). This project is an unofficial open-source engine & converter (MIT License) intended for personal archival and preservation.

> [!NOTE]
> *You and Me and Her: A Love Story* contains mature themes (18+). Intended for adult players who own the original game.

---

## What's Inside

| Stat | Value |
| --- | --- |
| **Source Engine** | Nitroplus `NPK3` (AES-256-CBC + Zstandard) &amp; Squirrel 3.x `RIQS` bytecode |
| **Scenes Compiled** | **672** (`.nut` + `lang/en/*.nut` → `LRVN v1`) |
| **Dialogue Lines** | **16,639** English lines |
| **Voices Matched** | **7,095** `.ogg` lines (packed into `voice.pak`) |
| **Backgrounds / CGs** | **448** BGs + **513** CGs (resized to `480×272`) |
| **Standing Sprites** | **333** base sets |
| **BGM / SE** | **46** BGM tracks (`356` cues mapped via `bgmXX → ttbXX`) + **333** SEs |
| **Choices / Jumps** | **88** choice prompts · **508** scene jumps |
| **Defaults** | `x2` UI font · `VeraSerif` · `PC Original` text box · crisp vector button icons |
| **PSP Safety** | `scePowerRegisterCallback` + `PakArchive::reopen()` sleep/resume crash protection |

---

## XMB Preview

<p align="center">
  <img src="assets/PIC1.PNG" width="480" alt="You Me and Luminous XMB PIC1" />
</p>

---

## Quick Setup (Zero Mono · Zero ffmpeg)

1. Download **`YouMeAndLuminousSetup`** from the [Releases](https://github.com/nikita-crt/YouMeAndLuminous/releases) page (or run from source).
2. Point it to your PC folder containing `script.npk`, `cg.npk`, `sound.npk`, and `voice.npk`.
3. Select your PSP drive (auto-routes to `PSP/GAME/YouMeAndLuminous/`) or any local folder.
4. Click **Convert &amp; Install**.

### CLI Usage

```bash
pip install pillow cryptography
python3 tools/build_totono_data.py \
  --game-dir "/path/to/You and Me and Her" \
  --work "/path/to/work_dir"
```

---

## Controls (PSP / PPSSPP)

- **Cross (`X`) / Right**: Advance dialogue
- **Left / L**: Rewind / previous scene
- **R**: Skip forward / next scene
- **Square**: Backlog
- **Triangle**: Quick menu / save &amp; load
- **Start / Select**: System menu &amp; display settings

---

## Part of the Luminous Series

Manage &amp; update every Luminous port from one app with **[LuminousHub](https://github.com/nikita-crt/LuminousHub)**.

- License: **MIT**
- Architecture notes: [ARCHITECTURE.md](ARCHITECTURE.md)
