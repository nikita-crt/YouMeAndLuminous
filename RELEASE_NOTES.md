## v0.3.22

- **`SoftText` VRAM halving & `wrap_px` LRU cache (`src/soft_ui.hpp`, `src/soft_ui.cpp`):** renders pure-white glyph textures once and tints via hardware `SDL_SetTextureColorMod`/`AlphaMod` (cuts outlined/shadowed dialogue VRAM in half and stops fading alpha from thrashing cache), lowers PSP glyph cap to `48`, and caches the last 16 `wrap_px()` layouts to eliminate per-frame `TTF_SizeUTF8()` storms on 333 MHz MIPS.
- **Transition input consistency (`src/vn_vm.cpp`):** Confirm (`X`) now also completes active `bg_fade_active_` crossfades cleanly without skipping unread dialogue.
- **Reduced Memory Stick FAT32 wear (`src/vn_vm.cpp`, `src/vn_render.cpp`):** raised periodic autosave interval from every `10` to every `25` lines (scenario transitions, choices, and pause/exit still save immediately).
- No script rebuild required — just update **`EBOOT.PBP`** (via Luminous Hub or GitHub Releases).
- Synced `kVersion` and `APP_VERSION` to **`0.3.22`**.

---

## v0.3.21

- **Instant memory-only Save/Load replay (`src/vn_engine.hpp`, `src/vn_saves.cpp`):** rewritten `load_state_file()` replays `0..saved.pc` in RAM with zero intermediate Memory Stick I/O, saves/restores `C <last_select>` (backward-compatible) for `OP_IF`/`OP_JUMP`, clears sprites on `OP_BLACKOUT`, and restores camera, zoom, `crt_active_`, `retro_box_active_`, `glitch_active_`, persistent screen veil, and tone state.
- **PSP 2 MB VRAM budget & FX texture cleanup (`src/vn_engine.cpp`, `src/vn_render.cpp`, `src/vn_vm.cpp`):** split `ensure_loading_texture()` / `release_loading_texture()` / `ensure_crt_texture()` so `fx_loading.png` (~510 KB–1 MB) is freed immediately when the loading card finishes or is skipped; added `clear_render_fx_textures()` called from `clear_fx_textures()` / `release_vram()` / `~VnEngine()` to clean up procedural CRT/iris/mosaic streaming textures; switched sprite sorting to `std::stable_sort`.
- No script rebuild required — just update **`EBOOT.PBP`** (via Luminous Hub or GitHub Releases).
- Synced `kVersion` and `APP_VERSION` to **`0.3.21`**.

---

## v0.3.20

- **Setup Launcher reliability & Windows/Linux polish (`tools/setup_gui.py`, `tools/setup_base.py`):**
  - Fixed Python 3 `NameError` closure bug in conversion error dialogs.
  - Fixed **Play on PC** inside Linux AppImages (auto-injects bundled `usr/lib/player` into `LD_LIBRARY_PATH`) and Windows `pc_bin` DLL lookup, plus checks for `data/scripts` before launch.
  - Enabled **Windows HiDPI awareness** (`SetProcessDpiAwareness`), safe Windows PSP drive detection (`GetLogicalDrives` + `GetDriveTypeW` + `SetErrorMode`, zero "No Disk" popups), silent `CREATE_NO_WINDOW` `ffmpeg` calls, window icon (`iconphoto`), cross-platform fonts (`Segoe UI` / `Noto Sans`), remembered source/output folders, and `--version` CLI flag.
- Synced `kVersion` and `APP_VERSION` to **`0.3.20`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.19

- **Fixed PSP Memory Stick FX timing drift (`src/vn_engine.cpp`, `src/vn_render.cpp`):**
  - **Deferred FX start clocks:** `bg_fade_start_`, `flash_start_`, `slot.fade_start`, and `slot.move_start` now use a deferred sentinel (`-1.f` / `-2.f`) so every fade, flash, and sprite animation starts on the **first rendered frame AFTER Memory Stick PNG/audio I/O finishes**, instead of losing 150–350 ms to disk reads.
  - **Top-of-frame `"Now Loading..."` gate:** `loading_active_` now renders and returns at the top of `render()` before stepping camera/zoom/shake/bg_fade/veil clocks, so queued scene animations no longer burn behind the black loading curtain.
  - **Transition-gated typewriter & Auto Mode:** `line_start_elapsed_` and Auto Mode now wait until `in_transition` clears so text begins typing smoothly as the textbox appears.
- Synced `kVersion` and `APP_VERSION` to **`0.3.19`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.18

- **Fixed PSP hardware colored garbage stripes above the `Original` textbox (`src/vn_render.cpp`):** on real Sony PSP hardware, SDL2's GU renderer pads texture rows to 16-byte / 16-pixel stride, so `1×28` (`s_feather_tex`), `1×24` (`s_fe_v`), `28×1` (`s_fe_h`), and `1×272` (`s_crt_tex`) static textures sampled uninitialized VRAM garbage (purple/cyan/yellow horizontal stripes). Replaced the gradient feathers with **14 / 8 zero-VRAM solid `fill()` bands**, widened `s_crt_tex` fallback to 16px-aligned `16×272`, and aligned `s_mos_tex` (`32×18`) and `s_circ_tex` (`64×36`) to 16px widths.
- Synced `kVersion` and `APP_VERSION` to **`0.3.18`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.17

- **Exact PC `function_tt.nut` FX timings (replacing v0.3.16 global multipliers):**
  - **`GameFilterTes` (`StartIn` / `DeleteIn`):** **`2000 ms`** (`500 ms` black-to-loading fade-in + `1000 ms` hold, matching `GameFilterIn` + `Wait(1000)`) chained into **`1000 ms`** `zzex_mosaic_01_00_1` reveal (**`3.0 s` total**, exact match to PC!).
  - **`GameFilterCrossSet`:** applied `fx_crt.png` at **`80%` alpha (`204/255`)** matching PC's `Fade("絵効果", 0, 800)`.
  - **`MetaSceneStart` / `MetaSceneChange` / `MetaSceneEnd`:** **`1000 ms`** CRT eyelid curtains matching PC's `Zoom(0, 1000, 2400, 0)`.
  - Removed the blunt `1.95×`/`1.55×`/`1.35×` VM multipliers in `src/vn_vm.cpp` so scripted durations play at true **1:1 PC speed** (Settings **Effects Speed** slider still scales on top).
- Synced `kVersion` and `APP_VERSION` to **`0.3.17`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.16

- **Fixed PSP hardware white seam line above the `Original` textbox (`src/vn_render.cpp`):** PSP's GU texture sampler defaults to `GU_REPEAT` wrap mode, so linear filtering on the cached `1×28` white gradient feather blended the opaque bottom white row (`a=246`) onto the top edge (`dy=0`). Added `SDL_ScaleModeNearest` and explicit transparent top pixel (`px[0] = 0`) on `s_feather_tex` (and `s_fe_v`/`s_fe_h` slide feather textures) so the gradient stays spotless on real PSP hardware.
- **Matched PC screen-effect pacing (`src/vn_vm.cpp`):** slowed `"Now Loading..."` (`1.95×`, floor `1.15s`), `OP_TRANSITION` wipes (`1.55×`, floor `0.42s`), `veil_*` fades (`1.35×`, floor `0.18s`), and `nega_flash` (`1.35×`, floor `0.75s`) to match `totono_en.exe`'s deliberate cinematic timing. The Settings **Effects Speed** slider (`1..5`) continues to scale on top.
- Synced `kVersion` and `APP_VERSION` to **`0.3.16`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.15

- **Full Squirrel `.nut` FX & Screen-Effect Parity Overhaul (`tools/sq_compile.py`, `tools/build_totono_data.py`, `src/vn_vm.cpp`, `src/vn_engine.cpp`, `src/vn_render.cpp`):**
  - **Fixed `Scale` permille parsing (`240` calls):** Nitroplus passes scale in permille (`1000=100%`, `1500=150%`, `2000=200%`), supports instant `ms=0` cuts and slow multi-second zoom-outs, and boosts `_l` (`2048×1152`) 2× close-up layers coherently.
  - **Fixed `Move` & `set_camera()` double-division bug (`245` calls):** removed the inherited `/ 16` and `/ 20` division in `set_camera()` that crushed pans to `0–1 px`, expanded `Move` beyond `背景`/`BG` to all visual CG/effect layers (`絵専*`, `絵演*`, `絵板*`, `絵赤*`, `絵向日*`), added dynamic overscan math so zero black edges ever appear, and scaled character sprites cohesively with `cam_zoom`.
  - **Fixed `Shake` (`56` calls) & added `BGPlainShake` (`13` calls):** fixed swapped `(ms, amp)` arguments and properly stopped active shakes when `ms==0` or `amp==0`.
  - **Real overlay layer stack + `FadeDelete`/`Delete` restoration:** deleting overlay CGs/effects (`絵背景` sunset sky in `a0111`, `絵演効果` phone in `a0112`, `絵専*` Aoi CRT vision in `a0113`, `_l` zoom layers) cleanly pops back to the underlying layer / base BG and zooms back out to `100%`.
  - **Persistent screen veil (`CreateColorSP*` vs `CreateColorEX*` + `Fade` + `FadeDelete`):** distinguishes opaque `SP` vs transparent `EX` color layers so blackouts and dazzling whiteouts hold and fade out cleanly without turning into brief flashes.
  - **Authentic `GameFilterTes` (all 8 modes) + real PC `fx_loading.png` & `fx_crt.png` extraction:** `build_totono_data.py` (including `--scripts-only` / LuminousHub `Rebuild Scripts`) converts `efgaゲーム画面ロード.png` and `effiテレビ画面用効果フィルター.png` (neutral-128 `OVERLAY` pre-baked into 480×272 RGBA) at install/rebuild time, and `render()` chains `"Now Loading..."` → progressive 1-draw-call `mosaic` dissolve → active CRT overlay seamlessly.
  - **Input polish:** pressing `X` during active `"Now Loading..."` or transition wipes finishes the transition cleanly without skipping unread dialogue; polished `render_phone()` `"100%"` battery badge alignment.
  - **GPU-cached 1-draw-call PSP transitions:** replaced `510`-rect mosaic loop with a cached `30×17` progressive threshold dissolve texture (`1` draw call), added cached `60×34` smooth `circle` iris (`1` draw call), `eyelid_close`/`eyelid_open` CRT phosphor curtains (`MetaScene*`), feathered `slide_*` wipes (`slide_01..04`), `WorldReCreateAccess` `nega_flash`, `WorldReCreateAct*` / `glitch_on`, `DrawDelete`, `EyeCatchIn`, `ClearFadeAll`, `CreateCameraEX`, `SetTone`, and `FadeFFR2`/`3`.
- Synced `kVersion` and `APP_VERSION` to **`0.3.15`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.14

- **PSP GPU draw-call optimization (`src/vn_render.cpp`):**
  - Replaced the per-frame `~120` `SDL_RenderDrawLine` calls in the `Original` white feathered dialogue gradient with a single cached `1×28` texture + solid fill (**~120 → 2 draw calls/frame**, `112 B` VRAM).
  - Replaced the per-frame `136` `SDL_RenderDrawLine` CRT scanline calls with a single cached `1×272` texture (**136 → 1 draw call/frame**, `1 KB` VRAM).
- Synced `kVersion` and `APP_VERSION` to **`0.3.14`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.13

- **Performance optimization (`src/vn_engine.cpp`):** added early-return in `VnEngine::set_char()` when the same sprite is already active at the slot (eliminating redundant `IMG_Load()`, RGBA conversion, CPU pixel scans, and VRAM uploads) plus in-memory `s_bottom_pad_cache` per sprite stem.
- Synced `kVersion` and `APP_VERSION` to **`0.3.13`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.12

- **Hard-break for long unbroken tokens (`SoftText::wrap_px`):** added UTF-8-safe character-level line breaking when a single token exceeds `max_w`.
- Synced `kVersion` and `APP_VERSION` to **`0.3.12`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.11

- **Authentic `TotonoPhone` smartphone styling:** redesigned `render_phone()` in `src/vn_render.cpp` to match the PC game's matte charcoal body (`rgb(44, 49, 49)`), deep teal-blue flat keypad (`rgb(28, 73, 103)`), sage-mint Call button (`rgb(114, 172, 152)`), dark Back/Del keys (`rgb(26, 26, 26)`), and `152×260` proportions (no copyrighted assets bundled).
- **Authentic `"Now Loading..."` palette:** updated the loading ring and text glow from neon cyan to PC's soft lavender-silver (`rgb(176, 169, 189)` / `rgb(246, 244, 252)`).
- Synced `kVersion` and `APP_VERSION` to **`0.3.11`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.10

- **Real `MoveCameraN2` argument parsing (`sq_compile.py`):** all 17 calls across `function_select`, `a1131`, `e1135c`, `e1165`, `e3512`, and `e3521b` now emit real `OP_CAMERA(dx, dy, dur)` pans and continuous `OP_ZOOM(-1, to_pct, dur)` zooms/zoom-outs (from permille `scale`), including camera resets back to `(0, 0)` and `100%`.
- Synced `kVersion` and `APP_VERSION` to **`0.3.10`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.9

- **Decoupled CRT filter (`crt_active_`) from 4th-wall retro box (`retro_box_active_`):**
  - `MetaSceneStart` now emits `retro_on` instead of forcing `crt_on`.
  - `MetaSceneChange("Open")` no longer forces `crt_off` prematurely.
  - `MetaSceneEnd` / `MetaSceneChangeDelete` emit `retro_off`.
  - CRT scanlines/phosphor overlay are now driven exclusively by `GameFilterTes` and `WorldReCreateNoizSet`/`Delete`, and can coexist cleanly with tone filters.
  - Both flags are preserved in rollback snapshots and reset on scenario load / CG jump.
- **Continuous `Scale` (`OP_ZOOM`) chaining:** `sq_compile.py` now emits `-1` as the `from_pct` sentinel so `OP_ZOOM` smoothly interpolates from the current `cam_zoom_to_` instead of jumping to `100%` or `118%`.
- Synced `kVersion` and `APP_VERSION` to **`0.3.9`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.8

- **Fixed 4-line text clipping on PSP (`Original` style):** widened the text column (`tx=52`, `tw=316` clear of the chevron and `SKIP`/`AUTO`), anchored lines upward from a safe `12px` bottom margin, and dynamically expanded the feathered white gradient band so 3–5 line paragraphs never clip off the bottom of the PSP screen.
- **Matched PC sans-serif typography:** `Original` style now renders with **`Open Sans`** (`FontKind::Body`) matching `totono_en.exe`.
- Synced `kVersion` and `APP_VERSION` to **`0.3.8`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.7

- Fixed `Optional Add-Ons` copy-paste strings (`453 Scenes` → **`671 Scenes`**, `vo.ypf` → **`voice.npk`**).
- Synced `kVersion` and `APP_VERSION` to **`0.3.7`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.6

- Synced `kVersion` and installer `APP_VERSION` to **`0.3.6`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.5

- Wired **real background camera pans (`Move`)** and **screen color fades/flashes (`CreateColorEXadd` / `CreateColorSPadd` / `CreateColorEX` / `CreateColorSP`)** directly from Totono's Squirrel `.nut` bytecode into **`OP_CAMERA` (27)** and **`OP_FLASH` (22)** — including the slow vertical staircase pan in `a0001` and the sunlit white door flash opening into the rooftop sky in `a0111`.
- Added automatic overscan zoom guard during `OP_CAMERA` pans so no black edges ever appear on PSP.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.4

- Automatically hide the **dialogue textbox and quick bar** during active **BG crossfades**, **`OP_TRANSITION` masks**, and **`Now Loading...` glitch cards** so scene transitions play cleanly uninterrupted (matching PC *You and Me and Her*).

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.3

- Redesigned the **`Original` dialogue textbox** to match the real PC *You and Me and Her* presentation (verified side-by-side against `GE-Proton10-34`):
  - Full-width **soft feathered white bottom gradient** (removed the rounded pink border and blue top hairline).
  - Clean dark charcoal text (`#1E1E24`) with generous PC left margin and minimal speaker header.
  - Added the minimalist animated **`⌄` advance chevron** and subtle **`- SKIP` / `- AUTO`** indicators on the right.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.2

- Improved readability of the **retro CRT / meta textbox**:
  - Boosted foreground text contrast on real PSP LCDs (`#20223E` on `#B2B8C6` slate; `#145432` for quiz questions).
  - Added a matching beveled **speaker name tab** above the top-left of the retro textbox so speaker names remain visible during CRT/meta scenes.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.1

- Fixed **CRT / phone / meta-scene start and end timing** to match PC `script.npk` exactly:
  - Removed the leftover hardcoded `sc_lo` triggers in `src/vn_vm.cpp` (`load_scenario`) that forced CRT and `Now Loading...` on for the entire duration of `a0113`, `e1165b`, etc.
  - Mapped **`GameFilterTes(StartIn)` → `crt_on`** and **`DeleteIn`/`DeleteOut`/`DeleteZeroIn` → `crt_off`** (in `a0113`, the phone CRT filter now runs strictly from line 12 to line 19, matching PC).
  - Mapped **`MetaSceneChange("Close")`** to a timed `meta_loading` card and **`MetaSceneChange("Open")` / `MetaSceneChangeDelete()` / `MetaSceneEnd()`** to **`crt_off`**.
  - Separated **`WorldReCreateAccess`** (timed `Now Loading...` card + shake, no stuck CRT), **`WorldReCreateNoizSet` / `WorldReCreateNoizDelete`** (exact CRT on/off bounds), and **`WorldReCreateNoiz`** (brief noise pulse + shake instead of spamming `Now Loading...`).
  - Added **`RecoFilter` → `OP_TONE("sepia")`** and **`RecoFilterDelete` → `OP_TONE("")`**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.3.0

- Replaced hardcoded per-scene effect triggers with a unified, script-driven **`LRVN` screen effects architecture** compiled directly from Totono's real Squirrel `.nut` calls:
  - Added **`OP_SHAKE` (`32`)** driven by `Shake` calls across all story scripts.
  - Added **`OP_ZOOM` (`33`)** driven by `Scale` and `MoveCameraN2` calls.
  - Added **`OP_FX` (`34`)** driven by `MetaSceneStart`, `MetaSceneChange`, `MetaSceneEnd`, `WorldReCreateAccess`, and `WorldReCreateNoiz` (`meta_loading` card, `crt_on` / `crt_off` overlay).
  - Added **`OP_TRANSITION` (`35`)** driven by `Transition` calls and `cg/data/*.png` masks (`eyelid`, `circle`, `noise`, `mosaic`, `slide_u`/`slide_d`/`slide_l`/`slide_r`).
- All new opcodes respect the **Screen Effects** toggle in Settings and run with zero extra RAM allocations on PSP.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.29

- Fixed **Totono**'s `Now Loading...` glitch card, **CRT scanline overlay**, **screen shake**, and **camera zoom** triggers against the real `script.npk` scenario list:
  - Added **`a0113`** (*first phone scene*), **`e1165b`** (*snatch phone + `MetaSceneChangeSet`*), and **`c7111a`** (*security camera `efev防犯カメラ`*).
  - Moved `tone_type_ = "crt"` outside `if (start_pc == 0)` so resuming a mid-scene save still displays the CRT overlay.
  - Boosted CRT phosphor wash & scanline contrast for visibility on real PSP LCD panels.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.28

- Completed the remaining 3 PSP-safe 4th-wall equivalents for **You Me and Luminous**:
  - **PSP Nickname / corruption:** reads the console nickname via `sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME)` (fallback to OS username / `"Player"` on PC) and displays a subtly glitched variant during meta-locked states (`"For <name> · Just Miyuki"`).
  - **Safe fake crash / reboot (`Screen::FakeReboot`):** repeated Save/Load attempts while locked trigger a CRT glitch `MEMORY_OVERRIDE` reboot sequence referencing the player's nickname and safely returning to the title screen without crashing or exiting the EBOOT.
  - **Recovered hint note (`data/MIYUKI.txt`):** automatically writes a harmless original atmospheric note to `<data_dir>/MIYUKI.txt` during meta lock and adds a built-in reader in **Digital Museum → Stats**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.27

- Added subtle haunted rose wash, CRT scanlines, and rolling tracking bar to the **`"You Me and Miyuki"`** title screen when `lock_title` or `saveload_lock` is active.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.26

- Added smooth **camera zoom-in / zoom-out** transitions (`SDL_Rect` ease-out, zero extra RAM) on the door (`a1131`) and phone (`e1165`, `e1165b`) scenes.
- Added decaying **screen shake** on dramatic meta break moments (`c7111a`, `e1165b`).
- Both respect the **Screen Effects** toggle in Settings.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.25

- Added **Totono's retro beveled slate-gray textbox** (`#A8AEBC`) for dramatic/meta scenes (`c7111a`, `e1165b`, and `CRT` scenes) and Miyuki's **`Q. ...` quiz questions** (forest-green text).
- Added Miyuki's pink-bordered **`Select`** quiz choice box with underlined hyperlink-style options.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.24

- Added native **`Now Loading...` glitch tile transition card** and **`CRT` scanline phone-video overlay** (plus `sepia` tone) for **Totono**'s key phone/meta scenes (`e1165`, `e1165c`, `e1167d`, `e2209d`, `e3311`, `e3512`) — zero extra RAM/textures and no script rebuild required.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.23

- Fixed Windows self-updater asset lookup to download and extract `<Game>-Windows-and-PSP.zip` (replacing `<Game>Setup.exe` + `EBOOT.PBP` in place and relaunching automatically).
- Synced launcher `APP_VERSION` to `0.2.23`.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.22

- Customized **Backlog** overlay palette (dark plum/rose/sky & light `Sakura Daylight`), replacing the inherited `euphoria` blue.
- Includes the fixed `--scripts-only` `/cg/` sprite classification in `tools/build_totono_data.py` (`OP_CHAR = 2,998`).

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.21

- Windows Setup launcher now self-updates in place (downloads `.exe.new`, swaps via `.bat`, and relaunches automatically instead of downloading side-by-side or opening GitHub).
- Synced launcher `APP_VERSION` to `0.2.21`.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.20

- Replaced the inherited `Clinical White` light theme with **`Sakura Daylight`** (*Rose & sky afternoon*).

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.19

- Wired all real Totono phone number branches inside `OP_PHONE` (`phone_press()`):
  - **`a0113t` (Aoi's phone):** dialing **`99905140514`**, **`99905230523`**, or **`99956116886`** now jumps directly to its real target scene (`a0113v`, `a0113w`, `a0113x`); other numbers show `"No answer..."` so you can retry.
  - **`e3424a` (Miyuki's phone):** dialing **`05140514`** branches directly to `e3424h` (and `999*` continues to `e3425`).
- No script rebuild required for this update — just update `EBOOT.PBP` via **Luminous Hub**.

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.18

- Fixed the 1-frame Auto Mode text flicker when advancing to the next line.
- Added **`Auto: Wait for Voice`** option in Settings (`Display, Fonts & Audio`).

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

## v0.2.17

- Fixed `Display Font` override so dialogue fonts work independently of `GUI Font`.
- Dynamic `line_h` scaling at `x2 / X-Large` font scale for `480×272` PSP fit.
- Customized choice selector palette (rose / sky-blue).

> **Note:** No copyrighted game files are included. Supply your own PC copy of the game.

---

# Luminous Prohibited Release Notes

## v0.1.3

### Improved
- **Custom Music & SFX player:** replaced the inherited summer landscape with a bespoke themed deck, horizon, orb glow, status pill, and footer for this port.
- **Right-aligned XMB `PIC1.PNG`:** moved all title text, divider, and bunny art to the right so the PSP XMB game icon never covers them.
- **Authentic `PC Original` text box:** replaced *Yosuga no Sora*'s sky-blue strip with a game-accurate **stark clinical steel-white** dialogue box (selectable under **Display & Fonts → Style → PC Original**).
- **Custom theme pair:** replaced *Sora Summer* with **Prohibited Slate / Clinical White** themes and matching live backgrounds.

---

## v0.1.2

### Improved
- **Dynamic word-wrapping choice cards**: synced Milk's auto-wrapping `render_choices()` layout (preserving each game's signature dark palette).
- **Exact choice save/load**: saving right on a decision (`OP_START_SELECT`) now restores the exact choice menu and flags on reload.
- **UTF-8 / Latin-1 polish**: synced `utf8_snap_len()` typewriter clipping and printable Latin-1 support across all 6 Luminous engines.
- **Theme-matched backlog & comment cleanup**: matched backlog cards to each game's palette and cleaned up legacy template comments.

---

## v0.1.1

### Fixed
- **Leftover Saya no Uta references**: updated `start()` prologue ID (`sy00_00` → `yst00140`), `character_dialogue_color()` cast (*Nemu, Kanae, Rin, Rika, Natsuki, Keisuke*), `main.cpp` archive/status copy (`.ypf`), and `BoxColorId::Midnight` label (`Prohibited Slate`).
- **Status pill truncation**: long scenario IDs no longer overflow the top-right status pill.

---

## v0.1.0

First public release of **Luminous Prohibited** — bring your legal PC copy of *euphoria* (YU-RIS `YPF v474`) to **PSP**, **PPSSPP**, **Windows**, and **Linux** with zero copyrighted assets included.

### Added

- **100% pure-Python YU-RIS `YPF v474` / `YSTB` pipeline (`ypf_extract.py`, `ystb_compile.py`, `build_euphoria_data.py`):**
  - Parses all 6 `.ypf` archives (`bn.ypf`, `sn.ypf`, `se.ypf`, `cg.ypf`, `cgsys.ypf`, `vo.ypf`) cleanly and builds a **`~1.1 GB`** PSP/PC pack in **~80 seconds** (zero Mono, zero `ffmpeg`).
  - Compiles all **453 story scenes** (**`34,098` English lines**), `1,749` BGs/Event CGs, `765` flush-bottom RGBA sprites, `21` BGM + `211` SFX `.ogg`, `835` BGM cues (`bgm01..14 -> m01..14`), and `9,446` voices in `voice.pak` (`9,929` voiced cues).
- **Prohibited Slate aesthetic & unified *Luminous Series* XMB art:**
  - Deep obsidian & electric ice-cyan UI, matching text box, choice cards, `Log` pill, `PIC1.PNG` (`480×272`), and `ICON0.PNG` (`144×80`).
  - 3-column Route Flowchart (*Common*, *Heroines*, *Finale* — all `12 / 12` nodes verified).
- **GUI installers for Windows & Linux:**
  - **`LuminousProhibited-Windows-and-PSP.zip`**: `LuminousProhibitedSetup.exe`, `LuminousProhibited.exe` PC player, and PSP `EBOOT.PBP`.
  - **`LuminousProhibitedSetup-x86_64.AppImage`**: self-contained Linux GUI installer + PC player **+ bundled `EBOOT.PBP`** inside `usr/bin/EBOOT.PBP`.
  - Hardened `resolve_install_target()` so a drive labeled `PSP` is never mistaken for the inner `PSP/GAME/` directory.
- **Engine stability:**
  - Includes the `SDL_mutex` voice-thread safety fix, exact `kTotalScriptLines = 34098`, and exact save/load dialogue & flag restoration.
  - Verified full 453-scene headless QA: `SC_OK=453/453`, `FLOW_FAIL=0`, `ADV=34,002`, `VOICED=9,929`, `SAVE_LOAD=1`.
