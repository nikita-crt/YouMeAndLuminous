<div align="center">

<img src="docs/assets/you-me-and-luminous.png" alt="You Me and Luminous logo" width="160">

# You Me and Luminous

Bring your legal PC copy of **You and Me and Her: A Love Story (Totono)** (Nitroplus `NPK3`) to **PSP**, **PPSSPP**, **Windows**, and **Linux**.

![Platform](https://img.shields.io/badge/platform-PSP%20%7C%20PPSSPP%20%7C%20Windows%20%7C%20Linux-informational)
![Engine](https://img.shields.io/badge/engine-C%2B%2B17%20%2F%20SDL2-00599C)
![Version](https://img.shields.io/badge/version-v0.3.22-blue)
![Assets](https://img.shields.io/badge/game%20files-not%20included-green)
![License: MIT](https://img.shields.io/badge/license-MIT-green)

</div>

> [!CAUTION]
> **18+ / NSFW & Mature Content Warning**
>
> *You and Me and Her: A Love Story* is an adult visual novel (**18+ / NSFW**) containing sexually explicit scenes, **psychological horror, violence, and disturbing meta-narrative themes**.
>
**Supported PC version:** *You and Me and Her: A Love Story (Totono)* — PC JAST USA / Steam Windows edition (Nitroplus `NPK3`).

> This repository contains **ZERO copyrighted, NSFW, or explicit game content** — only original MIT-licensed engine code, conversion tools, open-source fonts, documentation, and original branding. You must supply your own legally obtained PC copy (JAST USA or Steam) to build and run it.

---

## Features & Specs

- **672 story scenes** compiled from `script.npk` (`.nut` + `lang/en/*.nut` Squirrel 3.x `RIQS` table) → `scripts/*.lrvn` (`16,639` English lines)
- **448 backgrounds & 513 CGs** (`480×272`) + **333 sprite base sets** from `cg.npk`
- **46 BGM (`356` cues via `bgmXX → ttbXX`) & 333 SFX** from `sound.npk` + **7,095 voice lines** matched from `voice.npk` (7,765 `.ogg` total) into `voice.pak` (`LRPK v1`)
- **88 choice prompts & 508 scene jumps** parsed directly from bytecode
- **Full persistent 4th-wall meta system (`lr::MetaState`):** compiles real `OP_META_SET`/`OP_META_CLEAR` opcodes (`saveload_lock`, `lock_title`, `about_save`, `miyuki_true`, `aoi_true`, `complete`) persisted in `data/meta_state.cfg` across reboots — locks Save/Load/Delete, plays real `z92/*` voiced reactions from `data/meta_lines.txt`, and dynamically swaps the title screen to **"You Me and Miyuki"**.
- **Theme:** *Miyuki Rose / Aoi Sky* · **Totono Soundtrack Player** · **PC Original** twilight-rose text box
- **Defaults:** `x2` menu scale, *Vera Serif* typography, clean HUD (status pill & quick bar off), crisp vector button icons
- **36 save slots**, exact choice/flag save/load, backlog w/ voice replay, auto/skip/rollback, real-scene flowchart (`a0001` → `e2201`) & Digital Museum
- **PSP sleep/resume protection:** `scePowerRegisterCallback` + `PakArchive::reopen()`
- **Converter:** 100% pure Python (`cryptography` + `zstd`, zero Mono, zero `ffmpeg`)
- **Right-aligned XMB art:** `PIC1.PNG` (`480×272`) keeps the left side clear so the PSP XMB game icon never covers the title or logo.

## Quick Setup

Download the latest release from **[GitHub Releases](https://github.com/nikita-crt/YouMeAndLuminous/releases/latest)**:

- **Windows:** extract `YouMeAndLuminous-Windows-and-PSP.zip` and run **`YouMeAndLuminousSetup.exe`** (includes PC player + `EBOOT.PBP`).
- **Linux:** download **`YouMeAndLuminousSetup-x86_64.AppImage`**, run `chmod +x YouMeAndLuminousSetup-x86_64.AppImage`, and launch it (bundles **`EBOOT.PBP`** inside!).
- **Update existing PSP install in one click:** use **[Luminous Hub](https://github.com/nikita-crt/LuminousHub/releases/latest)**.

### CLI Conversion

```bash
pip install pillow cryptography zstandard
python3 tools/build_totono_data.py --game-dir "/path/to/You and Me and Her" --work "/path/to/work_dir"
```

---

## Luminous Series

| Project | Target | Themes | Latest |
| --- | --- | --- | --- |
| **[Luminous Rabbit](https://github.com/nikita-crt/LuminousRabbit)** | *Yosuga no Sora* (KiriKiri 2) | Sora Summer / Twilight Haruka | `v1.9.25` |
| **[Luminous Rabbits](https://github.com/nikita-crt/LuminousRabbits)** | *Haruka na Sora* (Entis GLS) | Sora Summer / Twilight Haruka | `v0.1.21` |
| **[Luminous Song](https://github.com/nikita-crt/LuminousSong)** | *Saya no Uta* (Nitroplus NPA) | Crimson Song / Saya Mist | `v0.1.21` |
| **[Luminous Milk](https://github.com/nikita-crt/LuminousMilk)** | *Milk inside a bag of milk* (Ren'Py) | Milk Void / Milk Static | `v0.1.17` |
| **[Luminous Prohibited](https://github.com/nikita-crt/LuminousProhibited)** | *euphoria* (YU-RIS v474) | Prohibited Slate / Clinical White | `v0.1.20` |
| **[Luminous Black](https://github.com/nikita-crt/LuminousBlack)** | *Bible Black* (ActiveSoft A98) | Obsidian Gold / Crimson Ritual | `v0.1.22` |
| **[Luminous Agape](https://github.com/nikita-crt/LuminousAgape)** | *Maggot Baits* (YU-RIS v481) | Agape Amber / Amber Parchment | `v0.1.21` |
| **[Luminous Dead](https://github.com/nikita-crt/LuminousDead)** | *Dead Days* (YU-RIS v500) | Dead Ash / Overcast Mist | `v0.1.21` |
| **[You Me and Luminous](https://github.com/nikita-crt/YouMeAndLuminous)** | *You and Me and Her* (Nitroplus NPK3) | Miyuki Rose / Sakura Daylight | `v0.3.8` |
| **[Luminous Muramasa](https://github.com/nikita-crt/LuminousMuramasa)** | *Full Metal Daemon Muramasa* (Nitroplus NPK3) | Forged Crimson / Ivory Washi | `v0.1.22` |
| **[Luminous Clown](https://github.com/nikita-crt/LuminousClown)** | *Gore Screaming Show* (Black Cyc GPK/SPT) | Carnival Crimson / Porcelain Big-Top | `v0.1.21` |
| **[Luminous Hub](https://github.com/nikita-crt/LuminousHub)** | All-in-one PSP `EBOOT.PBP` Updater | Detects PSP, update status & self-update | `v0.1.23` |

---

## License & Credits

MIT License (`LICENSE`). *You and Me and Her: A Love Story* is © Nitroplus / JAST USA. MIT-licensed fan engine/preservation project.
